--!strict
-- The sky of a wild land and the camera's own part in it: sun and light for any hour, a haze that glows towards the
-- sun, cumulus with lit tops and flat bases, and an exposure that opens up under trees.
--
-- `CloudCompute` paints clouds into a small picture of the whole sky, which is right for what water and glass
-- mirror and too soft to look at. Here they are marched once for each four pixels that show sky.
--
--   local WildSky = require((script :: any).WildSky)
--   WildSky.Set({ Hour = 8, Cover = 0.4, Sight = 9000 })
--   -- and in a client script, for a camera that goes under trees:
--   WildSky.Adapt(layer)
local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

local WildSky = {}

export type Sky = {
	-- 0 to 24.
	Hour: number?,
	-- What a clock shows then, for birds and crickets, where the sun was put elsewhere for its light. Else it is `Hour`.
	Clock: number?,
	-- Share of the sky under cloud, 0 to 1.
	Cover: number?,
	-- Metres after which two thirds of the light is haze.
	Sight: number?,
	-- Degrees north.
	Latitude: number?,
	Seed: number?,
	-- How much of the light is the sun's, 1 as on a clear day.
	Sun: number?,
	-- Stops the eye is opened for the whole picture, 0 as by day.
	Open: number?,
	-- How golden the sun and the haze are beyond what the height of the sun gives, 0 to 1.
	Warm: number?,
}

-- Shared by both programs: noise from whole numbers, so that every device draws the same clouds.
local CLOUDS = [[
#pragma parameter vec4 sun = 0, 1, 0, 0
#pragma parameter vec4 light = 1, 1, 1, 0.4
#pragma parameter vec4 haze = 0.6, 0.7, 0.8, 9000
#pragma parameter vec4 air = 0.3, 0.4, 0.6, 0

// Metres over the sea to the flat bases, and from there to the tallest top.
const float BASE = 1100.0, TALL = 950.0;
// Metres from one cloud to the next.
const float APART = 2300.0;
// Long steps through clear air until one meets a cloud, then short ones from the step before.
const int STEPS = 84;
const float LONG = 34.0, SHORT = 7.0;
// Places in a cloud that are lit, each for as much of what is seen of it.
const int LIT = 6;

uint Mixed(uint h) {
	h ^= h >> 16;
	h *= 0x7feb352du;
	h ^= h >> 15;
	h *= 0x846ca68bu;
	return h ^ (h >> 16);
}

float Value(ivec3 cell) {
	return float(Mixed(uint(cell.x) * 0x8da6b343u ^ uint(cell.y) * 0xd8163841u ^ uint(cell.z) * 0xcb1ab31fu) >> 8) / 16777215.0;
}

float Flat(vec2 p, int salt) {
	ivec2 c = ivec2(floor(p));
	vec2 f = fract(p);
	f = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
	return mix(
		mix(Value(ivec3(c, salt)), Value(ivec3(c + ivec2(1, 0), salt)), f.x),
		mix(Value(ivec3(c + ivec2(0, 1), salt)), Value(ivec3(c + ivec2(1, 1), salt)), f.x),
		f.y
	);
}

float Solid(vec3 p) {
	ivec3 c = ivec3(floor(p));
	vec3 f = fract(p);
	f = f * f * (3.0 - 2.0 * f);
	vec4 low = vec4(Value(c), Value(c + ivec3(1, 0, 0)), Value(c + ivec3(0, 1, 0)), Value(c + ivec3(1, 1, 0)));
	vec4 high = vec4(Value(c + ivec3(0, 0, 1)), Value(c + ivec3(1, 0, 1)), Value(c + ivec3(0, 1, 1)), Value(c + ivec3(1, 1, 1)));
	vec4 all_ = mix(low, high, f.z);
	return mix(mix(all_.x, all_.y, f.x), mix(all_.z, all_.w, f.x), f.y);
}

// How high the cloud over a place goes, 0 for none to 1. Banks with single heaps in them, steep at the side.
float Heap(vec2 at) {
	int salt = int(air.w);
	vec2 p = at / APART;
	p += 0.4 * vec2(Flat(p * 2.3 + 3.0, salt + 3), Flat(p * 2.3 + 11.0, salt + 4));
	float bank = Flat(p * 0.47 + 5.1, salt + 5), big = Flat(p * 1.3, salt), tower = Flat(p * 3.4 + 7.7, salt + 1), small = Flat(p * 7.9 + 1.3, salt + 2);
	float sum = 0.30 * bank + 0.34 * big + 0.24 * tower + 0.12 * small;
	float over = sum - (0.30 + 0.40 * (1.0 - light.w));
	if (over <= 0.0) return 0.0;
	// A small cloud is flat, and only a wide one has towers.
	return min(pow(over * 3.6, 0.85) * (0.4 + 0.75 * tower * big * 2.0), 1.0);
}

// How thick the cloud is at a place, 0 for clear air. `near` is 0 far off, where its finest knobs are smaller than a pixel.
float Thick(vec3 at, float near) {
	float h = (at.y - BASE) / TALL;
	if (h <= 0.0 || h >= 1.0) return 0.0;
	// Air that rises turns over, or a heap would stand as a column, and its base would be cut with a knife.
	float turned = Solid(at / 410.0) - 0.5;
	h -= 0.13 * (turned + 0.5) * (1.0 - h);
	if (h <= 0.0) return 0.0;
	float heap = Heap(at.xz + turned * 420.0 * h);
	if (heap <= h - 0.05) return 0.0;
	vec3 p = at / 260.0;
	// Round knobs with sharp creases between them, on ever smaller ones. `knobs` is small in the creases, where the
	// air comes in.
	float knobs = 0.5 * abs(Solid(p) * 2.0 - 1.0) + 0.3 * abs(Solid(p * 2.17 + 3.1) * 2.0 - 1.0);
	if (near > 0.0) knobs += near * (0.18 * abs(Solid(p * 4.7 + 9.2) * 2.0 - 1.0) + 0.1 * abs(Solid(p * 10.3 + 5.4) * 2.0 - 1.0));
	knobs += 0.09 * (1.0 - near);
	float edge = min(heap - h, heap * 0.8) - 0.85 * max(0.42 - knobs, 0.0) - 0.03;
	return clamp(edge * 5.5, 0.0, 1.0) * smoothstep(0.0, 0.1, h);
}

vec4 Pass(PassInput i) {
	vec3 ray = CameraRay(i.UV);
	if (ray.y < 0.012 || light.w <= 0.0) return vec4(0.0);
	// The picture is half as wide and half as high as the screen's: any of its pixels that shows sky needs the cloud.
	vec2 off = i.Texel;
	if (!IsSky(i.UV) && !IsSky(i.UV + vec2(off.x, off.y)) && !IsSky(i.UV + vec2(-off.x, off.y)) &&
		!IsSky(i.UV + vec2(off.x, -off.y)) && !IsSky(i.UV - off)) return vec4(0.0);
	vec3 eye = CameraPosition();
	if (eye.y > BASE) return vec4(0.0);
	float enters = (BASE - eye.y) / ray.y, leaves = min((BASE + TALL - eye.y) / ray.y, enters + 9000.0);
	if (enters > 60000.0) return vec4(0.0);
	// A little noise between neighbours hides where the long steps end.
	float shift = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
	float long_ = (leaves - enters) / LONG, step_ = long_;
	float near = 1.0 - smoothstep(3500.0, 9000.0, enters);

	vec3 toSun = normalize(sun.xyz);
	float along = dot(ray, toSun);
	// Light goes on through a cloud more than it turns: the rim before the sun shines.
	float phase = 0.72 + 1.5 * pow(max(along, 0.0), 12.0) + 0.3 * along * along;
	// What is seen of the cloud, by how much of it lies before: x its share and y that times the way to it.
	vec2 seen[LIT];
	for (int k = 0; k < LIT; ++k) seen[k] = vec2(0.0);
	float left = 1.0;
	float t = enters + (0.3 + 0.4 * shift) * long_, clear_ = 0.0;
	for (int k = 0; k < STEPS && t < leaves; ++k, t += step_) {
		vec3 at = eye + ray * t;
		float thick = Thick(at, near);
		if (thick <= 0.0) {
			clear_ += step_;
			if (clear_ > long_) step_ = long_;
			continue;
		}
		clear_ = 0.0;
		if (step_ == long_) {
			step_ = long_ / SHORT;
			t -= long_;
			continue;
		}
		float stops = 1.0 - exp(-thick * min(step_, 260.0) * 0.016);
		float share = stops * left;
		seen[min(int((1.0 - left + 0.5 * share) * float(LIT)), LIT - 1)] += share * vec2(1.0, t);
		left *= 1.0 - stops;
		if (left < 0.02) break;
	}
	if (left >= 0.999) return vec4(0.0);
	// Lit after the march and not in it: neighbours meet the cloud at other steps, and would wait for each other.
	float met = 0.0, weight = 1.0 - left;
	vec3 sum = vec3(0.0);
	for (int k = 0; k < LIT; ++k) {
		if (seen[k].x <= 0.0) continue;
		vec3 at = eye + ray * (seen[k].y / seen[k].x);
		// What lies between here and the sun.
		float shade = 0.0, reach = 45.0;
		for (int j = 0; j < 4; ++j) {
			shade += Thick(at + toSun * reach, 0.0) * reach;
			reach *= 1.9;
		}
		// Straight light, and what has been turned about many times and gets much further in.
		float direct = exp(-shade * 0.011) + 0.34 * exp(-shade * 0.0022);
		float h = clamp((at.y - BASE) / TALL, 0.0, 1.0);
		sum += (light.rgb * direct * phase * 0.78 + air.rgb * (0.5 + 0.75 * h)) * seen[k].x;
		met += seen[k].y;
	}
	// Far clouds go into the haze and are gone where the sky itself is all haze.
	float far = met / weight;
	float clear = exp(-far / (haze.w * 3.2));
	float shown = (1.0 - left) * smoothstep(0.012, 0.05, ray.y);
	return vec4(mix(haze.rgb, sum / weight, clear) * shown, shown);
}
]]

local FILM = [[
#pragma parameter vec4 sun = 0, 1, 0, 1
#pragma parameter vec4 light = 1, 1, 1, 0.4
#pragma parameter vec4 haze = 0.6, 0.7, 0.8, 9000
#pragma parameter vec4 look = 1, 1, 0, 0

vec4 Pass(PassInput i) {
	vec3 seen = Colour(i.UV).rgb;
	vec3 ray = CameraRay(i.UV);
	bool sky = IsSky(i.UV);
	if (sky && ray.y > 0.0) {
		// Half as wide and high as the screen, and each pixel a little off by lot: nine of them make a smooth one.
		vec4 cloud = vec4(0.0);
		for (int y = -1; y <= 1; ++y)
			for (int x = -1; x <= 1; ++x)
				cloud += Previous(i.UV + vec2(x, y) * i.Texel * 2.0) / float((1 << abs(x)) * (1 << abs(y)) * 4);
		seen = seen * (1.0 - cloud.a) + cloud.rgb;
	}
	// The same haze lies before the sky, thick where one looks along it, so no line parts the far sea from the sky.
	if (sky) seen = mix(haze.rgb, seen, exp(-500.0 / (max(ray.y, 0.0005) * haze.w)));
	// Haze sends the sun's light on the way it came, so the land before the sun swims in it.
	float along = max(dot(ray, normalize(sun.xyz)), 0.0);
	float way = sky ? 40000.0 * (1.0 - 0.8 * smoothstep(0.0, 0.5, ray.y)) : i.Depth;
	float glow = (0.10 * along * along + 0.30 * pow(along, 8.0)) * (1.0 - exp(-way / haze.w));
	seen += light.rgb * glow * look.y;
	seen *= exp2(look.z);
	float grey = dot(seen, vec3(0.2126, 0.7152, 0.0722));
	// Lamp light is bright enough for eyes that see no colour by the moon.
	float warm = smoothstep(0.02, 0.16, seen.r - seen.b) * smoothstep(1.15, 1.5, seen.r / max(seen.g, 0.001));
	return vec4(max(mix(vec3(grey), seen, max(look.x, warm)), vec3(0.0)), 1.0);
}
]]

-- What a client adds for its own eye: only the script of the world may change what stands in `Lighting` already.
local EYE = [[
#pragma parameter float exposure = 1

vec4 Pass(PassInput i) {
	return vec4(Colour(i.UV).rgb * exposure, 1.0);
}
]]

-- The sky takes light and not colour as a screen has it. This is the light that shows as `colour`: the way back
-- through the engine's film curve, as the engine itself takes it for the colour of fog.
local function shown(colour: Color3): Color3
	local function light(channel: number): number
		local mapped = math.min(channel, 0.96) ^ 2.2
		local square, line = mapped * 2.43 - 2.51, mapped * 0.59 - 0.03
		return math.max((-line - math.sqrt(math.max(line * line - 0.56 * square * mapped, 0))) / (2 * square), 0)
	end
	return Color3.new(light(colour.R), light(colour.G), light(colour.B))
end

local function linear(colour: Color3): Color3
	return Color3.new(colour.R ^ 2.2, colour.G ^ 2.2, colour.B ^ 2.2)
end

-- The way to the sun at an hour on a latitude, as the engine places it. By night it is under the land.
local function sunOf(hour: number, degrees: number): Vector3
	local angle, latitude = (hour - 12) / 24 * 2 * math.pi, math.rad(degrees)
	return Vector3.new(math.sin(angle), math.cos(angle) * math.cos(latitude), math.cos(angle) * math.sin(latitude))
end

local function smooth(low: number, high: number, value: number): number
	local t = math.clamp((value - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

-- What the sky shows for the sun's height: the sine of it, from below the horizon to overhead.
type Key = { Height: number, Zenith: Color3, Horizon: Color3, Sun: Color3, Power: number, Sky: number }
local KEYS: { Key } = {
	{ Height = -0.3, Zenith = Color3.fromRGB(18, 27, 52), Horizon = Color3.fromRGB(42, 54, 80), Sun = Color3.fromRGB(255, 120, 60), Power = 0, Sky = 1.5 },
	{ Height = -0.06, Zenith = Color3.fromRGB(44, 58, 98), Horizon = Color3.fromRGB(150, 130, 134), Sun = Color3.fromRGB(255, 130, 70), Power = 0, Sky = 3 },
	{ Height = 0.05, Zenith = Color3.fromRGB(76, 104, 156), Horizon = Color3.fromRGB(216, 192, 168), Sun = Color3.fromRGB(255, 168, 98), Power = 1.6, Sky = 2 },
	{ Height = 0.25, Zenith = Color3.fromRGB(78, 122, 184), Horizon = Color3.fromRGB(208, 212, 210), Sun = Color3.fromRGB(255, 216, 166), Power = 2.2, Sky = 1 },
	{ Height = 0.55, Zenith = Color3.fromRGB(70, 122, 192), Horizon = Color3.fromRGB(194, 212, 226), Sun = Color3.fromRGB(255, 240, 216), Power = 2.35, Sky = 1 },
	{ Height = 1, Zenith = Color3.fromRGB(60, 116, 190), Horizon = Color3.fromRGB(186, 208, 226), Sun = Color3.fromRGB(255, 247, 232), Power = 2.5, Sky = 1 },
}

-- The moon stands across from the sun, so it is up while the sun is down and always full.
local MOON = { Colour = Color3.fromRGB(178, 204, 255), Power = 0.3 }

local function keyAt(height: number): Key
	local before = KEYS[1]
	for _, key in KEYS do
		if key.Height >= height then
			local way = if key.Height > before.Height then (math.max(height, before.Height) - before.Height) / (key.Height - before.Height) else 0
			return {
				Height = height,
				Zenith = before.Zenith:Lerp(key.Zenith, way),
				Horizon = before.Horizon:Lerp(key.Horizon, way),
				Sun = before.Sun:Lerp(key.Sun, way),
				Power = before.Power + (key.Power - before.Power) * way,
				Sky = before.Sky + (key.Sky - before.Sky) * way,
			}
		end
		before = key
	end
	return before
end

local function part(class: string, name: string): any
	local found = Lighting:FindFirstChild(name)
	if found == nil then
		local made = Instance.new(class :: any) :: Instance
		made.Name = name
		made.Parent = Lighting
		found = made
	end
	return found
end

local function pass(name: string, source: string, order: number): any
	local shader = part("ShaderScript", name .. "Shader")
	if shader.Source ~= source then
		shader.Source = source
	end
	local drawn = part("RenderPass", name)
	drawn.Shader = shader.Name
	drawn.Stage = Enum.PassStage.Transparent
	drawn.Order = order
	return drawn
end

-- Where the airs are when they do not say.
local LATITUDE = 40
local now = { Hour = 10, Clock = 10, Cover = 0.4, Sight = 12000, Latitude = LATITUDE, Seed = 1, Sun = 1, Open = 0, Warm = 0 }

-- What was last set.
function WildSky.Now(): typeof(now)
	return table.clone(now)
end

-- Sets what is given and keeps the rest. Cheap enough for a slider or a day that passes.
function WildSky.Set(sky: Sky)
	now.Clock = sky.Hour or now.Clock
	for name, value in sky :: any do
		(now :: any)[name] = value
	end
	-- As the engine places its sun, so clouds and haze are lit from where the shadows say.
	local toSun = sunOf(now.Hour, now.Latitude)
	local key = keyAt(toSun.Y)
	key.Sun = key.Sun:Lerp(Color3.fromRGB(255, 184, 112), now.Warm)
	key.Horizon = key.Horizon:Lerp(Color3.fromRGB(222, 202, 176), now.Warm)
	local closed = smooth(0.6, 0.95, now.Cover)
	-- The engine has one light in its sky. By night it is the moon, and it changes over while neither shines.
	local night = toSun.Y < -0.06
	-- Clouds stand so high that a sun just under the horizon still lights them, red.
	local after = 0.85 * smooth(-0.24, -0.05, toSun.Y) * smooth(0.12, 0, toSun.Y) * (1 - closed)
	local down = toSun
	if night then
		toSun = -toSun
		key.Sun = MOON.Colour
		key.Power = MOON.Power * smooth(0.06, 0.3, toSun.Y)
	end
	local power = key.Power * now.Sun * (1 - 0.86 * closed)
	local dull = Color3.fromRGB(168, 174, 182)
	local horizon, zenith = key.Horizon:Lerp(dull, closed * 0.85 * math.min(key.Sky, 1)), key.Zenith:Lerp(dull, closed * 0.8 * math.min(key.Sky, 1))

	local rim = horizon

	Lighting.GeographicLatitude = now.Latitude
	Lighting.ClockTime = if night then (now.Hour + 12) % 24 else now.Hour
	-- The hour of the sun, by night too, and what a clock shows.
	Lighting:SetAttribute("Hour", now.Hour)
	Lighting:SetAttribute("Clock", now.Clock)
	-- The engine's sun fades with its height; this one keeps its strength down to the haze.
	Lighting.Brightness = power / math.max(toSun.Y, 0.12)
	Lighting.SunColor = linear(key.Sun):Lerp(Color3.new(1, 1, 1), closed)
	-- Under a closed sky dusk is only dim.
	local soft = (key.Sky + (math.min(key.Sky, 0.8) - key.Sky) * closed) * (1 - 0.25 * closed)
	-- With the sun down the land has its light from the blue overhead and little from the red rim.
	local blue = zenith:Lerp(Color3.new(0.5, 0.56, 0.7), 0.45)
	horizon = horizon:Lerp(blue, smooth(0.2, -0.03, down.Y) * 0.85)
	Lighting.OutdoorAmbient = Color3.new((0.45 * zenith.R + 0.22 * horizon.R) * soft, (0.45 * zenith.G + 0.22 * horizon.G) * soft, (0.45 * zenith.B + 0.22 * horizon.B) * soft)
	Lighting.Ambient = Color3.new(0.23 * horizon.R * soft, 0.25 * horizon.G * soft, 0.22 * horizon.B * soft)

	local dome = part("SkyboxCompute", "WildDome") :: SkyboxCompute
	dome.Shader = Enum.SkyboxComputeShader.Gradient
	dome.ZenithColor = shown(zenith)
	dome.HorizonColor = shown(rim)
	dome.GroundColor = shown(Color3.new(rim.R * 0.7, rim.G * 0.72, rim.B * 0.7))
	dome.SunSize = if closed < 0.9 then 0.0006 else 0

	local stars = part("StarsEffect", "WildStars") :: StarsEffect
	stars.Enabled = night
	-- Points and no discs: many faint ones and a few that shine.
	stars.Density = 0.09
	stars.Size = 0.75
	stars.Brightness = 1.5 * smooth(0.06, 0.3, toSun.Y) * (1 - closed)

	local haze = part("FogEffect", "WildHaze") :: FogEffect
	haze.Color = rim
	haze.Start = 0
	haze.HazeDistance = now.Sight
	haze.Enabled = true

	local bloom = part("BloomEffect", "WildBloom") :: BloomEffect
	bloom.Intensity = 0.16
	bloom.Threshold = 1.1
	bloom.Radius = 22

	local mist, sunlight = shown(rim), linear(key.Sun)
	local strength = math.min(power, 2.4) * smooth(-0.04, 0.06, toSun.Y)
	local clouds = pass("WildClouds", CLOUDS, 1)
	clouds.Composite = false
	clouds.Scale = 0.5
	clouds.Enabled = now.Cover > 0.02
	if after > strength then
		clouds:SetMaterialParameter("sun", Rect.new(down.X, math.max(down.Y, 0.03), down.Z, 0))
		clouds:SetMaterialParameter("light", Rect.new(0.86 * after, 0.38 * after, 0.24 * after, now.Cover))
	else
		clouds:SetMaterialParameter("sun", Rect.new(toSun.X, toSun.Y, toSun.Z, 0))
		clouds:SetMaterialParameter("light", Rect.new(sunlight.R * strength, sunlight.G * strength, sunlight.B * strength, now.Cover))
	end
	clouds:SetMaterialParameter("haze", Rect.new(mist.R, mist.G, mist.B, now.Sight))
	local above = shown(zenith:Lerp(rim, 0.3))
	clouds:SetMaterialParameter("air", Rect.new(above.R, above.G, above.B, now.Seed))
	-- Eyes see little colour by moonlight.
	local film = pass("WildFilm", FILM, 2)
	film:SetMaterialParameter("light", Rect.new(sunlight.R * strength, sunlight.G * strength, sunlight.B * strength, now.Cover))
	film:SetMaterialParameter("haze", Rect.new(mist.R, mist.G, mist.B, now.Sight))
	film:SetMaterialParameter("look", Rect.new(if night then 1.02 - 0.45 * smooth(0.06, 0.3, toSun.Y) else 1.02, 1 - closed, now.Open, 0))
	film:SetMaterialParameter("sun", Rect.new(toSun.X, toSun.Y, toSun.Z, 0))
end

-- The four airs that show the most of a land, in the order of a day.
WildSky.Airs = { "Morning", "Noon", "Evening", "Overcast" }
local AIRS: { [string]: Sky } = {
	Morning = { Hour = 6.7, Cover = 0.3, Sight = 4600 },
	Noon = { Hour = 10.6, Cover = 0.38, Sight = 24000 },
	Evening = { Hour = 17.45, Cover = 0.36, Sight = 13000 },
	Overcast = { Hour = 12, Cover = 0.97, Sight = 3600 },
}
function WildSky.Air(name: string)
	local air = AIRS[name]
	assert(air, `there is no air "{name}"`)
	-- What an air does not say is as on a clear day, whatever the last one was.
	local whole = { Latitude = LATITUDE, Sun = 1, Open = 0, Warm = 0 } :: any
	for key, value in air :: any do
		whole[key] = value
	end
	WildSky.Set(whole)
end

-- How much of the sun reaches a place past the crowns that stand between, 0 to 1. A high sun counts as whole, for the
-- light of a clearing at noon needs no other eye.
local function sunAt(eye: Vector3, toSun: Vector3, layer: VegetationLayer): number
	local low = smooth(0.5, 0.25, toSun.Y) * smooth(-0.05, 0.02, toSun.Y)
	if low <= 0 then
		return 1
	end
	local vegetation = game:GetService("VegetationService")
	local flat = (toSun * Vector3.new(1, 0, 1)).Unit
	local rise, open = math.max(toSun.Y, 0) / math.max(math.sqrt(1 - toSun.Y ^ 2), 0.1), 1
	for _, far in { 10, 24, 38 } do
		for _, plant in vegetation:GetPlantsNear(eye + flat * far, 8, layer, { Ground = false, Standing = true }) do
			local off = plant.Position - eye
			local along = off:Dot(flat)
			local beside = (Vector3.new(off.X, 0, off.Z) - flat * along).Magnitude
			if plant.Height > 6 and beside < 0.3 * plant.Height and off.Y + plant.Height > along * rise then
				open *= 0.6
			end
		end
	end
	return 1 - low * (1 - open)
end

-- Changes one of the airs for this land, where hills or trees want the sun elsewhere at that time of the day.
function WildSky.Change(name: string, sky: Sky)
	local air = AIRS[name]
	assert(air, `there is no air "{name}"`)
	for key, value in sky :: any do
		(air :: any)[key] = value
	end
end

-- The way to the sun in the air of that name, for whoever builds with its light in mind.
function WildSky.SunIn(name: string): Vector3
	local air = AIRS[name]
	assert(air, `there is no air "{name}"`)
	return sunOf(air.Hour or now.Hour, air.Latitude or LATITUDE)
end

-- Opens the exposure where crowns stand over the camera, as an eye does that comes in from a meadow, and in a clearing
-- that a low sun does not reach.
--
-- @param layer The wood. Its trees over six metres count.
-- @param most  Stops to open under a closed wood.
function WildSky.Adapt(layer: VegetationLayer, most: number?)
	local vegetation = game:GetService("VegetationService")
	local eyePass = pass("WildEye", EYE, 3)
	eyePass.Enabled = false
	-- How far the exposure is opened now, in stops, and where it goes.
	local opened, aim = 0, 0
	local limit, waited, first = most or 1.3, 1, true
	RunService.RenderStepped:Connect(function(passed: number)
		local camera = workspace.CurrentCamera :: Camera?
		if camera == nil then
			return
		end
		waited += passed
		if waited > 0.2 then
			waited = 0
			local eye = camera.CFrame.Position
			local open = 1
			for _, plant in vegetation:GetPlantsNear(eye, 14, layer, { Ground = false, Standing = true }) do
				-- A crown as wide as half its height. A camera over the tops is in the open.
				if plant.Height > 6 and eye.Y < plant.Position.Y + plant.Height * 0.8 then
					local out = (Vector3.new(eye.X, 0, eye.Z) - Vector3.new(plant.Position.X, 0, plant.Position.Z)).Magnitude
					open *= 1 - 0.55 * math.clamp(1.5 - 2.4 * out / plant.Height, 0, 1)
				end
			end
			aim = limit * math.max(1 - open, 0.85 * (1 - sunAt(eye, sunOf(tonumber(Lighting:GetAttribute("Hour")) or Lighting.ClockTime, Lighting.GeographicLatitude), layer)))
		end
		local next = if first and aim > 0 then aim else opened + (aim - opened) * (1 - math.exp(-passed * 1.6))
		first = first and aim == 0
		if math.abs(next - opened) > 0.002 then
			opened = next
			eyePass.Enabled = opened > 0.01
			eyePass:SetMaterialParameter("exposure", 2 ^ opened)
		end
	end)
end

return WildSky
