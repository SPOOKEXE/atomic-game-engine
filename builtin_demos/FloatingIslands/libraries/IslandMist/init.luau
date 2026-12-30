--!strict
-- A sea of cloud under the islands and torn mist between them, marched through the air for every fourth pixel and laid
-- over the picture where the rock and the trees leave it. The cloud is thick round `Banks` and thin elsewhere, so a
-- valley can be seen here and hidden there.
--
--   local IslandMist = require((script :: any).IslandMist)
--   IslandMist.Set({ Top = 190, Cover = 0.6, Wisps = 0.5 })
--
-- It takes its light from what `WildSky` has set, so call it after every change of that. On the server.
local Lighting = game:GetService("Lighting")

local IslandMist = {}

export type Mist = {
	-- Metres over the sea to the top of the cloud.
	Top: number?,
	-- Share of the valley under cloud, 0 to 1.
	Cover: number?,
	-- How much mist drifts between the islands, 0 to 1.
	Wisps: number?,
	-- How far the light goes into it, 1 as a rule. Less makes a darker, heavier cloud.
	Bright: number?,
	-- How much dark cloud is drawn over the sky, 0 to 1.
	Streaks: number?,
}

-- What both programs draw their noise from.
local NOISE = [[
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
	f = f * f * (3.0 - 2.0 * f);
	return mix(
		mix(Value(ivec3(c, salt)), Value(ivec3(c + ivec2(1, 0), salt)), f.x),
		mix(Value(ivec3(c + ivec2(0, 1), salt)), Value(ivec3(c + ivec2(1, 1), salt)), f.x),
		f.y
	);
}
]]

-- The cloud and the mist.
local AIR = [[
#pragma parameter vec4 sun = 0, 1, 0, 190
#pragma parameter vec4 light = 1, 1, 1, 0.6
#pragma parameter vec4 air = 0.6, 0.7, 0.8, 0.5
#pragma parameter vec4 haze = 0.7, 0.75, 0.8, 0.7

const int STEPS = 76;
// Metres of the first, and how much longer each is than the one before.
const float FIRST = 1.0, LONGER = 0.066;
// Metres to the last step. What lies further off has gone into the haze.
const float REACH = 3400.0;
// Metres after which two thirds of what is seen is haze.
const float SIGHT = 4200.0;

//NOISE

float Solid(vec3 p) {
	ivec3 c = ivec3(floor(p));
	vec3 f = fract(p);
	f = f * f * (3.0 - 2.0 * f);
	vec4 low = vec4(Value(c), Value(c + ivec3(1, 0, 0)), Value(c + ivec3(0, 1, 0)), Value(c + ivec3(1, 1, 0)));
	vec4 high = vec4(Value(c + ivec3(0, 0, 1)), Value(c + ivec3(1, 0, 1)), Value(c + ivec3(0, 1, 1)), Value(c + ivec3(1, 1, 1)));
	vec4 both = mix(low, high, f.z);
	return mix(mix(both.x, both.y, f.x), mix(both.z, both.w, f.x), f.y);
}

// How much the cloud belongs to a place: the crags to the west stand in it.
float West(vec2 at) {
	vec2 off = at - vec2(-430.0, -170.0);
	return exp(-dot(off, off) / 80000.0);
}

// Round heaps with folds between them, 0 to 1.
float Heaps(vec2 p, int salt) {
	return 1.0 - abs(Flat(p, salt) * 2.0 - 1.0);
}

// How high the cloud stands over a place, in metres over the sea. It lies in long banks with heaps on them.
float Crest(vec2 at, float time) {
	vec2 drift = vec2(1.6, 0.7) * time;
	float bank = Flat((at + drift * 0.6) / 610.0, 1), swell = Flat((at + drift) / 210.0, 2);
	float west = West(at), over = bank * 0.6 + swell * 0.4 - (1.0 - light.w - 0.6 * west);
	float body = clamp(over * 2.6, -0.4, 1.0);
	float heap = Heaps((at + drift * 1.4) / 92.0, 3) * 0.46 + Heaps((at.yx + drift * 1.9) / 41.0, 4) * 0.32 + Heaps((at + drift * 2.2) / 17.0, 5) * 0.22;
	return sun.w - 70.0 + body * 62.0 + 9.0 * west + (heap - 0.5) * (46.0 + 16.0 * west) * smoothstep(-0.1, 0.3, over);
}

// How thick the air is at a place, how deep that place lies in the cloud, 0 to 1, how high the cloud is there, and whether
// it is a fold or the round of a heap, 0 to 1.
vec4 Thick(vec3 at, float time, float near, float away) {
	float dense = 0.0, deep = 0.0, high = 0.0, bulge = 0.5;
	if (at.y < sun.w + 60.0) {
		high = Crest(at.xz, time);
		float under = high - at.y;
		if (under > -16.0) {
			vec3 p = at + vec3(1.6, 0.0, 0.7) * time * 1.5;
			// Round heaps with sharp folds between them.
			float fold = abs(Solid(p / 47.0) * 2.0 - 1.0) * 0.62;
			if (near > 0.0) fold += near * (abs(Solid(p / 17.0 + 5.0) * 2.0 - 1.0) * 0.36 + abs(Solid(p / 6.5 + 9.0) * 2.0 - 1.0) * 0.18);
			if (away < 130.0) fold += (1.0 - smoothstep(50.0, 130.0, away)) * abs(Solid(p / 2.6 + 13.0) * 2.0 - 1.0) * 0.12;
			bulge = smoothstep(0.12, 0.62, fold / (1.0 + 0.5 * near));
			float body = under / 10.0 + fold * 2.3 - 0.8;
			// It hangs over the valley and does not lie on its floor.
			dense = clamp(body, 0.0, 1.0) * smoothstep(-130.0, -55.0, at.y - sun.w) * 0.2;
			deep = clamp(under / 45.0, 0.0, 1.0);
		}
	}
	// What lies over the whole valley: thick between its trees, gone at the height of its peaks.
	dense += (0.0072 * exp(-max(at.y - sun.w + 60.0, 0.0) / 24.0) + 0.00022 * exp(-max(at.y - sun.w, 0.0) / 110.0)) * smoothstep(40.0, 260.0, away);
	// A veil that takes the colour of an island behind the first, and no more from what is further off.
	dense += 0.0013 * smoothstep(70.0, 150.0, away) * (1.0 - smoothstep(230.0, 420.0, away));
	// Torn sheets between the islands, drawn out by the wind.
	float band = smoothstep(sun.w - 30.0, sun.w + 40.0, at.y) * (1.0 - smoothstep(sun.w + 190.0, sun.w + 330.0, at.y));
	// Not all the way to the mountains, or nobody would see them.
	band *= 1.0 - 0.9 * smoothstep(220.0, 620.0, away);
	if (band > 0.0 && air.w > 0.0) {
		vec3 q = at + vec3(3.4, 0.0, 1.2) * time;
		float turned = Solid(q / vec3(120.0, 60.0, 120.0) + 9.0) - 0.5;
		q.xz += turned * vec2(90.0, 70.0);
		q.y += turned * 30.0;
		float sheet = Solid(q / vec3(150.0, 62.0, 120.0) + 3.0) * 0.55 + Solid(q / vec3(48.0, 21.0, 42.0) + 21.0) * 0.28 + Solid(q / vec3(15.0, 8.0, 13.0) + 33.0) * 0.17;
		dense += smoothstep(0.56 - 0.1 * air.w, 0.92, sheet) * 0.022 * air.w * band;
	}
	return vec4(dense, deep, high, bulge);
}

// What the air sends to the eye from before a pixel, and how much of what is behind it hides.
vec4 March(vec2 uv, float depth, float time) {
	vec3 eye = CameraPosition(), ray = CameraRay(uv);
	float ends = min(IsSky(uv) ? REACH : depth / max(dot(ray, CameraRay(vec2(0.5))), 0.2), REACH);
	// Neighbours start at other places on their first step, and the pass after this one smooths them out.
	float shift = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
	vec3 toSun = normalize(sun.xyz);
	float along = dot(ray, toSun);
	// Most light goes on through mist the way it came, so it burns before the sun.
	float phase = 0.55 + 0.35 * along * along + 1.6 * pow(max(along, 0.0), 9.0);
	float left = 1.0, start = 0.0, long_ = FIRST;
	vec3 sum = vec3(0.0);
	for (int k = 0; k < STEPS; ++k) {
		// Short steps near the eye and long ones far off.
		float far = start + long_ * shift;
		if (start >= ends) break;
		float through = min(long_, ends - start);
		start += long_;
		long_ *= 1.0 + LONGER;
		if (far >= ends) far = ends - 0.01;
		vec3 at = eye + ray * far;
		vec4 met = Thick(at, time, 1.0 - smoothstep(500.0, 1100.0, far), far);
		if (met.x <= 0.00002) continue;
		float stops = 1.0 - exp(-met.x * through);
		// The top of the cloud is in the sun. Its folds and its depth are not, nor the side of a heap that looks away from
		// it, which shows best with a sun that stands low.
		float slope = met.y > 0.0 || at.y < sun.w ? Crest(at.xz + normalize(toSun.xz + vec2(0.001)) * 11.0, time) - met.z : 0.0;
		float side = smoothstep(8.0, -7.0, slope) * mix(0.12, 1.15, met.w);
		float lit = exp(-2.2 * met.y) * (0.25 + 0.9 * side);
		vec3 shine = light.rgb * lit * phase * 0.5 + air.rgb * (0.13 + (0.1 + 0.74 * side) * (1.0 - 0.7 * met.y));
		float clear = exp(-far / SIGHT);
		sum += mix(haze.rgb, shine, clear) * stops * left;
		left *= 1.0 - stops;
		if (left < 0.01) break;
	}
	return vec4(sum, 1.0 - left);
}
]]

local FIELD = [[
//AIR
vec4 Pass(PassInput i) {
	return March(i.UV, i.Depth, i.Time);
}
]]

-- The high cloud, as fine as the picture. It covers all that writes no depth before the sky.
local SKY = [[
#pragma parameter vec4 sun = 0, 1, 0, 190
#pragma parameter vec4 light = 1, 1, 1, 0.6
#pragma parameter vec4 haze = 0.7, 0.75, 0.8, 0.7

//NOISE

// High cloud in sheets that the wind has drawn out and torn: light with its colour, and how much of the sky it covers.
vec4 Sheets(vec3 ray, vec3 toSun, float time) {
	if (ray.y < 0.01) return vec4(0.0);
	vec2 at = ray.xz / (ray.y + 0.2) * 1.1 + vec2(0.004, 0.002) * time;
	at = mat2(0.92, 0.39, -0.39, 0.92) * at;
	// A slow swirl bends it, and a quick one tears its edges.
	at += (vec2(Flat(at * 0.9, 11), Flat(at * 0.9 + 7.0, 12)) - 0.5) * 0.7;
	at += (vec2(Flat(at * 3.7, 17), Flat(at * 3.7 + 7.0, 18)) - 0.5) * 0.16;
	float wide = Flat(at * vec2(0.9, 1.4), 13) * 0.42 + Flat(at * vec2(2.1, 3.0), 14) * 0.26 + Flat(at * vec2(4.9, 6.4), 15) * 0.17 + Flat(at * vec2(11.0, 13.0), 16) * 0.1 + Flat(at * vec2(24.0, 27.0), 19) * 0.05;
	// It shines through where the sun stands behind it. That is lower than its shadows say, over what one looks at.
	vec3 glow = normalize(toSun * vec3(0.4, 0.5, 1.6));
	float along = max(dot(ray, glow), 0.0);
	float dark = smoothstep(0.38, 0.66, wide - 0.13 * pow(along, 6.0)), thin = smoothstep(0.22, 0.44, wide);
	vec3 pale = haze.rgb * 0.92 + light.rgb * (0.12 * along * along + 0.75 * pow(along, 11.0));
	vec3 heavy = haze.rgb * vec3(0.30, 0.31, 0.35) * (1.0 + 1.2 * pow(along, 4.0));
	// The edges of a dark cloud are bright on the side of the sun.
	vec3 colour = mix(pale, heavy, dark);
	// What is low is far, and white with haze.
	return vec4(mix(haze.rgb, colour, smoothstep(0.02, 0.34, ray.y)), mix(thin, 1.0, 0.94 * haze.w) * haze.w * smoothstep(0.01, 0.12, ray.y));
}

vec4 Pass(PassInput i) {
	return IsSky(i.UV) ? Sheets(CameraRay(i.UV), normalize(sun.xyz), i.Time) : vec4(0.0);
}
]]

-- Lays the mist over the picture, and keeps it from bleeding over the edge of what stands before it.
local OVER = [[
//AIR
vec4 Pass(PassInput i) {
	float own = log2(min(i.Depth, 9000.0) + 1.0);
	vec4 sum = vec4(0.0);
	float weight = 0.0, met = 0.0;
	// The pixels of the field, each with the depth it was marched to.
	vec2 cell = i.Texel * 2.0, at = i.UV / cell - 0.5, base = floor(at);
	for (int y = -1; y <= 2; ++y)
		for (int x = -1; x <= 2; ++x) {
			vec2 p = base + vec2(x, y), uv = clamp((p + 0.5) * cell, cell, 1.0 - cell), off = p - at;
			float there = log2(min(Depth(uv), 9000.0) + 1.0);
			float share = exp(-0.55 * dot(off, off)) * (exp(-9.0 * abs(there - own)) + 0.0004);
			sum += Previous(uv) * share;
			weight += share;
			met = max(met, there > own ? exp(-9.0 * abs(there - own)) : 1.0);
		}
	sum /= weight;
	// A leaf or a blade so thin that no pixel of the field met it has all of them behind it, and gets a march of its own.
	if (met < 0.3) sum = March(i.UV, i.Depth, i.Time);
	return vec4(sum.a > 0.0001 ? sum.rgb / sum.a : vec3(0.0), sum.a);
}
]]

-- The light that shows as `colour` once the engine's film curve has had it, as `WildSky` takes it for its sky.
local function shown(colour: Color3): Color3
	local function light(channel: number): number
		local mapped = math.min(channel, 0.96) ^ 2.2
		local square, line = mapped * 2.43 - 2.51, mapped * 0.59 - 0.03
		return math.max((-line - math.sqrt(math.max(line * line - 0.56 * square * mapped, 0))) / (2 * square), 0)
	end
	return Color3.new(light(colour.R), light(colour.G), light(colour.B))
end

local function pass(name: string, source: string, order: number): RenderPass
	local found = Lighting:FindFirstChild(name)
	if found ~= nil then
		return found :: RenderPass
	end
	local shader = Instance.new("ShaderScript")
	shader.Name = name .. "Shader"
	shader.Source = (string.gsub(string.gsub(source, "//AIR", function()
		return AIR
	end), "//NOISE", function()
		return NOISE
	end))
	shader.Parent = Lighting
	local made = Instance.new("RenderPass")
	made.Name = name
	made.Shader = shader.Name
	made.Stage = Enum.PassStage.Transparent
	made.Order = order
	made.Parent = Lighting
	return made
end

local now = { Top = 190, Cover = 0.55, Wisps = 0.5, Bright = 1, Streaks = 0.7 }

-- Sets what is given and keeps the rest.
--
-- @return The colour of the haze, linear, as the passes take it.
function IslandMist.Set(mist: Mist): Color3
	for name, value in mist :: any do
		(now :: any)[name] = value
	end
	local angle, latitude = (Lighting.ClockTime - 12) / 12 * math.pi, math.rad(Lighting.GeographicLatitude)
	local toSun = Vector3.new(math.sin(angle), math.cos(angle) * math.cos(latitude), math.cos(angle) * math.sin(latitude))
	local fog = Lighting:FindFirstChildOfClass("FogEffect") :: FogEffect
	local rim = shown(fog.Color)
	local sun = Lighting.SunColor
	local strength = math.min(Lighting.Brightness * math.max(toSun.Y, 0.12), 2.4) * now.Bright
	local sky, field = pass("IslandSky", SKY, 4), pass("IslandMist", FIELD, 5)
	local over = pass("IslandMistOver", OVER, 6)
	field.Composite = false
	field.Scale = 0.5
	for _, each in { sky, field, over } do
		each:SetMaterialParameter("sun", Rect.new(toSun.X, toSun.Y, toSun.Z, now.Top))
		each:SetMaterialParameter("light", Rect.new(sun.R * strength, sun.G * strength, sun.B * strength, now.Cover))
		each:SetMaterialParameter("haze", Rect.new(rim.R, rim.G, rim.B, now.Streaks))
	end
	for _, each in { field, over } do
		each:SetMaterialParameter("air", Rect.new(rim.R * 0.82 * now.Bright, rim.G * 0.86 * now.Bright, rim.B * 0.92 * now.Bright, now.Wisps))
	end
	return rim
end

return IslandMist
