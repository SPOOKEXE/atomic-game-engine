--!strict
-- The light of every shot, and the one place that writes it to the engine.
--
-- `Looks.All` holds the looks by name. Here are only those that a set starts its own from, or that stand in for
-- one. A set adds its looks with a `Looks.luau` in its folder that returns `{ [name]: Look }`; a name that is here
-- already is replaced. `Looks.Wear` puts one on at once, so a cut changes the whole picture on one frame.

local Lighting = game:GetService("Lighting")

local Types = require(script.Parent.Types)

local Looks = {}

-- A direction by compass and height in degrees: 0 is ahead of a camera nobody turned (-Z), 90 its right (+X).
function Looks.Direction(compass: number, height: number): Vector3
	local round, up = math.rad(compass), math.rad(height)
	return Vector3.new(math.sin(round) * math.cos(up), math.sin(up), -math.cos(round) * math.cos(up))
end

local rgb = Color3.fromRGB
local toward = Looks.Direction

-- Another look with some things changed.
local function like(look: Types.Look, changes: { [string]: any }): Types.Look
	local copy = table.clone(look) :: any
	for name, value in changes do
		copy[name] = value
	end
	return copy
end

-- The valley, and the evening that shots 13 to 18 share: the sun is low and warm, and the shade is mauve. The sun
-- should stand lower in each of them than in the one before.
-- Where the sea is in the picture, the fog and the horizon have nearly one colour: the fog lies on the sea and
-- never on the sky, so two colours would meet in a hard line.
local VALLEY: Types.Look = {
	Sun = toward(76, 12), Power = 2.2, SunSize = 0.07,
	Ambient = rgb(44, 50, 62), Outdoor = rgb(104, 112, 134),
	Zenith = rgb(112, 112, 156), Horizon = rgb(206, 190, 182), Ground = rgb(60, 70, 74), Air = 0.2,
	Clouds = { Cover = 0.62, Density = 0.7, Color = rgb(255, 226, 204) },
	Fog = { Color = rgb(196, 186, 182), Haze = 900 },
	Bloom = { Intensity = 0.5, Threshold = 0.95, Radius = 7 },
	Rays = { Strength = 0.48, Reach = 0.67 },
	Lens = { Range = 1.5, Radius = 2 },
	Exposure = 1, Saturation = 1.1, Contrast = 1.06,
	Warm = Vector3.new(1.12, 1.0, 0.84), Cool = Vector3.new(0.95, 0.99, 1.06), Vignette = 0.25, Far = 3400,
}

-- The storm in the canyon, before the evening.
local COAST: Types.Look = {
	Sun = toward(215, 26), Power = 2,
	Ambient = rgb(40, 46, 58), Outdoor = rgb(92, 104, 126),
	Zenith = rgb(52, 60, 86), Horizon = rgb(122, 142, 162), Ground = rgb(40, 70, 74), Air = 0.15,
	Clouds = { Cover = 0.82, Density = 1, Color = rgb(112, 118, 142) },
	Fog = { Color = rgb(116, 138, 158), Haze = 900 },
	Bloom = { Intensity = 0.4, Threshold = 1, Radius = 5 },
	Lens = { Range = 1.6, Radius = 2 },
	Exposure = 1, Saturation = 0.88, Contrast = 1.12,
	Warm = Vector3.new(1.16, 1.0, 0.78), Cool = Vector3.new(0.92, 0.99, 1.07), Vignette = 0.3, Far = 3400,
}

Looks.All = {
	-- 7: a misty valley in the late afternoon.
	ValleyMist = like(VALLEY, { Horizon = rgb(186, 188, 190), Fog = { Color = rgb(176, 184, 188), Haze = 700 } }),
	-- 11: the sun on the cliffs, dark clouds behind.
	CoastStorm = COAST,
	-- 12: the ridge at noon.
	ValleyRidge = like(VALLEY, {
		Sun = toward(130, 50), Power = 1.8, Zenith = rgb(120, 150, 184), Horizon = rgb(226, 232, 232),
		Clouds = { Cover = 0.72, Density = 0.7, Color = rgb(246, 246, 246) }, Fog = { Color = rgb(214, 222, 224), Haze = 1100 },
		Warm = Vector3.new(1.06, 1.02, 0.9), Cool = Vector3.new(0.96, 1, 1.03),
	}),
	-- 13, 18: sunset over the valley and the sea.
	ValleySunset = VALLEY,
	-- 15: the same evening, straight down the cliff. No shafts, for the sun is behind the eye, and little glow, for
	-- the surf is white enough.
	CoastCliff = like(VALLEY, {
		Sun = toward(220, 19), Power = 2.1, Ground = COAST.Ground, Clouds = COAST.Clouds, Fog = { Color = rgb(184, 172, 166), Haze = 1600 },
		Bloom = COAST.Bloom, Rays = false, Lens = COAST.Lens, Saturation = 0.88, Warm = Vector3.new(1.2, 1, 0.74),
	}),
	-- For greybox work: a clear day, all sharp.
	Plain = {
		Sun = toward(35, 44), Power = 1.7,
		Ambient = rgb(24, 34, 34), Outdoor = rgb(64, 84, 88),
		Zenith = rgb(74, 128, 190), Horizon = rgb(186, 206, 210), Ground = rgb(40, 52, 34), Air = 0.18,
		Clouds = { Cover = 0.4, Density = 0.5, Color = rgb(250, 250, 250) },
		Fog = { Color = rgb(150, 166, 128), Haze = 200 },
		Bloom = { Intensity = 0.4, Threshold = 1, Radius = 5 },
		Contrast = 1.08, Warm = Vector3.new(1.08, 1.02, 0.88), Cool = Vector3.new(0.93, 1, 1.02), Far = 2000,
	},
} :: Types.Looks

function Looks.Add(more: Types.Looks)
	for name, look in more do
		Looks.All[name] = look
	end
end

-- Shafts of light: how much open sky near the sun lies on the way from a pixel to it. At half the size, and
-- each pixel of a square of four by four starts at another place, which the grade evens out again.
-- `sun` is the way to the sun as the camera sees it, -Z ahead.
local SHAFTS = [[
#pragma parameter vec3 sun = 0, 0, 1
#pragma parameter float reach = 1
vec4 Pass(PassInput i) {
	float ahead = -sun.z;
	if (ahead < 0.05 || reach <= 0.0) return vec4(0.0);
	vec2 shape = vec2(lighting.Target.x * lighting.Target.w, 1.0);
	vec2 at = (i.UV - 0.5) * shape;
	vec2 middle = vec2(sun.x, -sun.y) / ahead * lighting.View.y * lighting.Target.w;
	vec2 toward = middle - at;
	float far = length(toward);
	toward *= min(far, reach) / max(far, 1e-4);
	ivec2 cell = ivec2(i.UV * lighting.Output.xy) & 3;
	float start = (float((cell.x * 5 + cell.y * 7 + cell.x * cell.y * 3) & 15) + 0.5) / 16.0;
	float light = 0.0;
	for (int step = 0; step < 20; ++step) {
		float along = (float(step) + start) / 20.0;
		vec2 place = at + toward * along;
		vec2 uv = place / shape + 0.5;
		if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) break;
		vec2 off = (place - middle) * 2.2;
		light += (IsSky(uv) ? 1.0 : 0.0) * (1.0 - along * 0.6) / (1.0 + dot(off, off));
	}
	return vec4(vec3(light / 14.0 * smoothstep(0.05, 0.5, ahead)), 1.0);
}
]]

-- The blur of speed. Each pixel is smeared along the way it goes over the picture while the shutter is open: the
-- camera's own movement, seen at the pixel's depth, so what is near and at the edge streaks and the horizon
-- stands. Tuft goes along with the camera, so nothing round `kept` moves, and none of it is smeared into the rest.
-- What is kept is an egg that stands along `up`: `radius` to each side, `slim` times less in height, with a soft edge.
-- Run twice: the second run, `part` 1/8, fills the gaps between the eight samples of the first.
-- `travel` and `turning` are how a thing that stands still moves before the lens, metres and radians in one opening
-- of the shutter.
local SPEED = [[
#pragma parameter vec3 travel = 0, 0, 0
#pragma parameter float part = 1
#pragma parameter vec3 turning = 0, 0, 0
#pragma parameter float radius = 1
#pragma parameter vec3 kept = 0, 0, 0
#pragma parameter float slim = 1
#pragma parameter vec3 up = 0, 1, 0
float Free(vec2 at, float focal, float depth) {
	vec3 off = vec3(at.x / focal, -at.y / focal, -1.0) * depth - kept;
	off += up * dot(up, off) * (slim - 1.0);
	return smoothstep(radius, radius * 1.5, length(off));
}
vec4 Pass(PassInput i) {
	vec2 shape = vec2(lighting.Target.x * lighting.Target.w, 1.0);
	float focal = lighting.View.y * lighting.Target.w;
	vec2 at = (i.UV - 0.5) * shape;
	float free = Free(at, focal, i.Depth);
	if (free <= 0.0) return vec4(0.0);
	vec3 ray = vec3(at.x / focal, -at.y / focal, -1.0);
	vec3 moved = cross(turning, ray) + travel / max(i.Depth, 0.05);
	vec2 way = (moved.xy + ray.xy * moved.z) * vec2(focal, -focal) * free;
	// At most a tenth of the picture's height.
	way *= min(1.0, 0.1 / max(length(way), 1e-5));
	if (length(way) * lighting.Target.y < 0.7) return vec4(0.0);
	way *= part / shape;
	vec3 sum = vec3(0.0);
	float weight = 0.0;
	for (int step = 0; step < 8; ++step) {
		vec2 uv = clamp(i.UV + way * ((float(step) + 0.5) / 8.0 - 0.5), i.Texel * 0.5, 1.0 - i.Texel * 0.5);
		float share = Free((uv - 0.5) * shape, focal, Depth(uv)) + 1e-4;
		sum += Colour(uv).rgb * share;
		weight += share;
	}
	return vec4(sum / weight, 1.0);
}
]]

-- The last word on every pixel, before the engine's own film curve. The fade is here and not a black
-- frame over the picture, so the lights go down last. A pass has room for four times four numbers and three
-- in a row do not go over an edge, hence their order.
local GRADE = [[
#pragma parameter vec3 warm = 1, 1, 1
#pragma parameter float exposure = 1
#pragma parameter vec3 cool = 1, 1, 1
#pragma parameter float saturation = 1
#pragma parameter vec3 shaft = 0, 0, 0
#pragma parameter float air = 100
#pragma parameter float contrast = 1
#pragma parameter float vignette = 0
#pragma parameter float shown = 1
vec4 Pass(PassInput i) {
	vec3 colour = max(Colour(i.UV).rgb, vec3(0.0));
	if (shaft.r > 0.0) {
		vec2 apart = i.Texel * 2.0;
		// Past the right and the lower edge lies a part of the image that nothing was drawn in.
		vec2 low = max(i.UV - apart, apart * 0.5), high = min(i.UV + apart, 1.0 - apart * 0.5);
		float light = Previous(low).r + Previous(vec2(high.x, low.y)).r + Previous(vec2(low.x, high.y)).r + Previous(high).r;
		// The light hangs in the air, so what is near stands before it.
		colour += shaft * light * 0.25 * (1.0 - exp(-i.Depth / air));
	}
	colour *= exposure;
	float light = dot(colour, vec3(0.2126, 0.7152, 0.0722));
	colour *= mix(cool, warm, smoothstep(0.04, 0.8, light));
	// Around the middle grey, so contrast alone does not make a picture lighter or darker.
	colour = pow(colour / 0.18, vec3(contrast)) * 0.18;
	light = dot(colour, vec3(0.2126, 0.7152, 0.0722));
	colour = max(mix(vec3(light), colour, saturation), vec3(0.0));
	colour *= 1.0 - vignette * smoothstep(0.35, 0.9, distance(i.UV, vec2(0.5)));
	return vec4(colour * shown * shown, 1.0);
}
]]

-- The engine's film curve is brighter than a screen in the middle; this puts a colour near where the look
-- names it when `Exposure` is 1.
local FILM = 0.52

local function made(class: string, name: string): any
	local instance = (Instance.new :: any)(class)
	instance.Name = name
	instance.Parent = Lighting
	return instance
end

type Kit = { Sky: any, Air: any, Clouds: any, Fog: any, Bloom: any, Shafts: any, Lens: any, Speed: { any }, Grade: any }
local kit: Kit? = nil

local function kitOf(): Kit
	local found = kit
	if found ~= nil then
		return found
	end
	made("ShaderScript", "TuftGrade").Source = GRADE
	made("ShaderScript", "TuftShafts").Source = SHAFTS
	made("ShaderScript", "TuftSpeed").Source = SPEED
	local built: Kit = {
		Sky = made("SkyboxCompute", "TuftSky"),
		Air = made("AtmosphereProcedural", "TuftAir"),
		Clouds = made("CloudCompute", "TuftClouds"),
		Fog = made("FogEffect", "TuftFog"),
		Bloom = made("BloomEffect", "TuftBloom"),
		Shafts = made("RenderPass", "TuftShaftsPass"),
		Lens = made("DepthOfFieldEffect", "TuftLens"),
		Speed = { made("RenderPass", "TuftSpeedPass"), made("RenderPass", "TuftSpeedFinePass") },
		Grade = made("RenderPass", "TuftGradePass"),
	}
	built.Sky.Shader = Enum.SkyboxComputeShader.Gradient
	built.Clouds.Shader = Enum.CloudComputeShader.Cumulus
	-- Broad heaps, as large as the ones in a real sky.
	built.Clouds.CellSize = 1.2
	built.Clouds.Detail = 0.55
	built.Clouds.Thickness = 0.18
	built.Clouds.Steps = 16
	built.Clouds.WindSpeed = 6
	built.Shafts.Shader = "TuftShafts"
	built.Shafts.Stage = Enum.PassStage.Transparent
	built.Shafts.Composite = false
	built.Shafts.Scale = 0.5
	built.Shafts.Order = 90
	-- After the skies and mists of the sets, before the light that hangs in the air.
	for index, pass in built.Speed do
		pass.Shader = "TuftSpeed"
		pass.Stage = Enum.PassStage.Transparent
		pass.Order = 79 + index
		pass.Enabled = false
		pass:SetMaterialParameter("part", if index == 1 then 1 else 1 / 8)
	end
	built.Grade.Shader = "TuftGrade"
	built.Grade.Stage = Enum.PassStage.Transparent
	built.Grade.Order = 100
	kit = built
	return built
end

function Looks.Wear(look: Types.Look)
	local now = kitOf()
	-- The engine places its sun by the hour and the latitude, and dims it as it sinks. This is the hour
	-- and the latitude at which it stands where the look wants it, and the light that is then lost.
	local sun = look.Sun.Unit
	Lighting.ClockTime = 12 + math.deg(math.atan2(sun.X, math.sqrt(sun.Y * sun.Y + sun.Z * sun.Z))) / 15
	Lighting.GeographicLatitude = math.deg(math.atan2(sun.Z, sun.Y))
	Lighting.Brightness = look.Power / math.max(sun.Y, 0.05)
	Lighting.Ambient = look.Ambient
	Lighting.OutdoorAmbient = look.Outdoor

	now.Sky.ZenithColor = look.Zenith
	now.Sky.HorizonColor = look.Horizon
	now.Sky.GroundColor = look.Ground or look.Horizon
	now.Sky.SunSize = 0.02 * (look.SunSize or 0.05)
	now.Air.Density = look.Air or 0
	now.Air.Color = look.Horizon

	local clouds, fog, bloom, rays, lens = look.Clouds, look.Fog, look.Bloom, look.Rays, look.Lens
	now.Clouds.Enabled = if clouds then true else false
	if clouds then
		now.Clouds.Cover = clouds.Cover
		now.Clouds.Density = clouds.Density
		now.Clouds.Color = clouds.Color
		now.Clouds.Height = clouds.Height or 0.5
		now.Clouds.WindDirection = clouds.Wind or Vector2.new(1, 0.3)
		now.Clouds.ShadowsEnabled = (clouds.Shadow or 0) > 0
		now.Clouds.ShadowStrength = clouds.Shadow or 0
	end
	now.Fog.Enabled = if fog then true else false
	if fog then
		now.Fog.Color = fog.Color
		now.Fog.Start = fog.Start or 0
		now.Fog.End = fog.End or 1000
		now.Fog.HazeDistance = fog.Haze or 0
	end
	now.Bloom.Enabled = if bloom then true else false
	if bloom then
		now.Bloom.Intensity = bloom.Intensity
		now.Bloom.Threshold = bloom.Threshold
		now.Bloom.Radius = bloom.Radius
	end
	now.Lens.Radius = if lens then lens.Radius else 0

	local grade = now.Grade
	now.Shafts.Enabled = if rays then true else false
	local tint = Vector3.zero
	if rays then
		now.Shafts:SetMaterialParameter("reach", rays.Reach)
		local color = rays.Color or look.Horizon
		tint = Vector3.new(color.R, color.G, color.B) * rays.Strength
	end
	grade:SetMaterialParameter("shaft", tint)
	grade:SetMaterialParameter("air", if fog and fog.Haze then fog.Haze else 200)
	grade:SetMaterialParameter("warm", look.Warm or Vector3.one)
	grade:SetMaterialParameter("cool", look.Cool or Vector3.one)
	grade:SetMaterialParameter("exposure", (look.Exposure or 1) * FILM)
	grade:SetMaterialParameter("saturation", look.Saturation or 1)
	grade:SetMaterialParameter("contrast", look.Contrast or 1)
	grade:SetMaterialParameter("vignette", look.Vignette or 0)
end

-- Tells the shafts of light where the sun is for an eye at `frame`.
function Looks.See(look: Types.Look, frame: CFrame)
	kitOf().Shafts:SetMaterialParameter("sun", frame:VectorToObjectSpace(look.Sun.Unit))
end

-- What is sharp now, in metres from the eye; nil for all of it.
function Looks.Focus(look: Types.Look, metres: number?)
	local lens = look.Lens
	local now = kitOf()
	now.Lens.Enabled = metres ~= nil and lens ~= nil and lens.Radius > 0
	if metres ~= nil and lens then
		now.Lens.Intensity = 1
		now.Lens.FocusDistance = metres
		now.Lens.FocusRange = metres * lens.Range
	end
end

-- What stays sharp in the blur of speed, as the camera sees it: an egg round `At` that stands along `Up`.
export type Kept = { At: Vector3, Up: Vector3, Radius: number, Height: number }

-- The blur of speed, or none when `travel` is left out. `travel` is how a thing that stands still moves before the
-- lens in one opening of the shutter.
function Looks.Speed(travel: CFrame?, kept: Kept?)
	local axis, angle = (travel or CFrame.identity):ToAxisAngle()
	for _, pass in kitOf().Speed do
		pass.Enabled = travel ~= nil
		if travel ~= nil then
			pass:SetMaterialParameter("travel", travel.Position)
			pass:SetMaterialParameter("turning", axis * angle)
			-- A place behind the lens keeps nothing.
			pass:SetMaterialParameter("kept", if kept then kept.At else Vector3.new(0, 0, 100))
			pass:SetMaterialParameter("up", if kept then kept.Up else Vector3.yAxis)
			pass:SetMaterialParameter("radius", if kept then kept.Radius else 1)
			pass:SetMaterialParameter("slim", if kept then kept.Radius / kept.Height else 1)
		end
	end
end

-- How much of the picture is there, from 1 to black at 0.
function Looks.Fade(shown: number)
	kitOf().Grade:SetMaterialParameter("shown", shown)
end

return Looks
