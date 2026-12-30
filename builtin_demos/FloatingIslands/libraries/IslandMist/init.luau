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

local FIELD = [[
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
	return sun.w - 70.0 + body * 62.0 + 2.0 * west + (heap - 0.5) * (34.0 + 12.0 * west) * smoothstep(-0.1, 0.3, over);
}

// How thick the air is at a place, how deep that place lies in the cloud, 0 to 1, and how high the cloud is there.
vec3 Thick(vec3 at, float time, float near, float away) {
	float dense = 0.0, deep = 0.0, high = 0.0;
	if (at.y < sun.w + 60.0) {
		high = Crest(at.xz, time);
		float under = high - at.y;
		if (under > -16.0) {
			vec3 p = at + vec3(1.6, 0.0, 0.7) * time * 1.5;
			// Round heaps with sharp folds between them.
			float fold = abs(Solid(p / 47.0) * 2.0 - 1.0) * 0.62;
			if (near > 0.0) fold += near * abs(Solid(p / 17.0 + 5.0) * 2.0 - 1.0) * 0.32;
			float body = under / 15.0 + fold * 1.9 - 0.55;
			// It hangs over the valley and does not lie on its floor.
			dense = clamp(body, 0.0, 1.0) * smoothstep(-130.0, -55.0, at.y - sun.w) * 0.11;
			deep = clamp(under / 45.0, 0.0, 1.0);
		}
	}
	// What lies over the whole valley: thick between its trees, gone at the height of its peaks.
	dense += (0.0035 * exp(-max(at.y - sun.w + 60.0, 0.0) / 24.0) + 0.00022 * exp(-max(at.y - sun.w, 0.0) / 110.0)) * smoothstep(40.0, 260.0, away);
	// Torn sheets between the islands, drawn out by the wind.
	float band = smoothstep(sun.w - 30.0, sun.w + 40.0, at.y) * (1.0 - smoothstep(sun.w + 190.0, sun.w + 330.0, at.y));
	// Not all the way to the mountains, or nobody would see them.
	band *= 1.0 - 0.9 * smoothstep(220.0, 620.0, away);
	if (band > 0.0 && air.w > 0.0) {
		vec3 q = at + vec3(3.4, 0.0, 1.2) * time;
		float turned = Solid(q / vec3(120.0, 60.0, 120.0) + 9.0) - 0.5;
		q.xz += turned * vec2(90.0, 70.0);
		q.y += turned * 30.0;
		float sheet = Solid(q / vec3(170.0, 30.0, 130.0) + 3.0) * 0.62 + Solid(q / vec3(52.0, 13.0, 46.0) + 21.0) * 0.38;
		dense += smoothstep(0.62 - 0.1 * air.w, 0.86, sheet) * 0.030 * air.w * band;
	}
	return vec3(dense, deep, high);
}

// High cloud in sheets that the wind has drawn out: light with its colour, and how much of the sky it covers.
vec4 Sheets(vec3 ray, vec3 toSun, float time) {
	if (ray.y < 0.015) return vec4(0.0);
	vec2 at = ray.xz / (ray.y + 0.16) * 1.1 + vec2(0.004, 0.002) * time;
	// Turned a little to the wind, and bent by a slow swirl.
	at = mat2(0.92, 0.39, -0.39, 0.92) * at;
	at += (vec2(Flat(at * 0.9, 11), Flat(at * 0.9 + 7.0, 12)) - 0.5) * 1.3;
	float wide = Flat(at * vec2(0.7, 1.5), 13) * 0.5 + Flat(at * vec2(1.7, 4.2), 14) * 0.27 + Flat(at * vec2(3.9, 11.0), 15) * 0.15 + Flat(at * vec2(9.0, 27.0), 16) * 0.08;
	float dark = smoothstep(0.40, 0.64, wide), thin = smoothstep(0.26, 0.46, wide);
	float along = max(dot(ray, toSun), 0.0);
	// Thin cloud shines round the sun and thick cloud is grey all over.
	vec3 pale = haze.rgb * 1.06 + light.rgb * (0.10 * along * along + 0.5 * pow(along, 14.0));
	vec3 heavy = haze.rgb * vec3(0.36, 0.42, 0.52);
	vec3 colour = mix(pale, heavy, dark * (1.0 - 0.75 * pow(along, 5.0)));
	return vec4(colour, mix(thin, 1.0, haze.w * haze.w * 0.8) * haze.w * smoothstep(0.015, 0.16, ray.y));
}

vec4 Pass(PassInput i) {
	vec3 eye = CameraPosition(), ray = CameraRay(i.UV);
	float ends = min(IsSky(i.UV) ? REACH : i.Depth / max(dot(ray, CameraRay(vec2(0.5))), 0.2), REACH);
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
		vec3 met = Thick(at, i.Time, 1.0 - smoothstep(500.0, 1100.0, far), far);
		if (met.x <= 0.00002) continue;
		float stops = 1.0 - exp(-met.x * through);
		// The top of the cloud is in the sun. Its folds and its depth are not, nor the side of a heap that looks away from
		// it, which shows best with a sun that stands low.
		float slope = met.y > 0.0 || at.y < sun.w ? Crest(at.xz + normalize(toSun.xz + vec2(0.001)) * 11.0, i.Time) - met.z : 0.0;
		float side = smoothstep(9.0, -7.0, slope);
		float lit = exp(-2.2 * met.y) * (0.25 + 0.9 * side);
		vec3 shine = light.rgb * lit * phase * 0.5 + air.rgb * (0.2 + (0.22 + 0.55 * side) * (1.0 - 0.65 * met.y));
		float clear = exp(-far / SIGHT);
		sum += mix(haze.rgb, shine, clear) * stops * left;
		left *= 1.0 - stops;
		if (left < 0.01) break;
	}
	if (IsSky(i.UV)) {
		vec4 sheets = Sheets(ray, toSun, i.Time);
		sum += sheets.rgb * sheets.a * left;
		left *= 1.0 - sheets.a;
	}
	return vec4(sum, 1.0 - left);
}
]]

-- Lays it over the picture, and keeps it from bleeding over the edge of what stands before it.
local OVER = [[
vec4 Pass(PassInput i) {
	float own = log2(min(i.Depth, 9000.0) + 1.0);
	vec4 sum = vec4(0.0);
	float weight = 0.0;
	// The pixels of the field, each with the depth it was marched to.
	vec2 cell = i.Texel * 2.0, at = i.UV / cell - 0.5, base = floor(at);
	for (int y = -1; y <= 2; ++y)
		for (int x = -1; x <= 2; ++x) {
			vec2 p = base + vec2(x, y), uv = clamp((p + 0.5) * cell, cell, 1.0 - cell), off = p - at;
			float there = log2(min(Depth(uv), 9000.0) + 1.0);
			float share = exp(-0.55 * dot(off, off)) * (exp(-9.0 * abs(there - own)) + 0.0004);
			sum += Previous(uv) * share;
			weight += share;
		}
	sum /= weight;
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
	shader.Source = source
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
function IslandMist.Set(mist: Mist)
	for name, value in mist :: any do
		(now :: any)[name] = value
	end
	local angle, latitude = (Lighting.ClockTime - 12) / 12 * math.pi, math.rad(Lighting.GeographicLatitude)
	local toSun = Vector3.new(math.sin(angle), math.cos(angle) * math.cos(latitude), math.cos(angle) * math.sin(latitude))
	local fog = Lighting:FindFirstChildOfClass("FogEffect") :: FogEffect
	local rim = shown(fog.Color)
	local sun = Lighting.SunColor
	local strength = math.min(Lighting.Brightness * math.max(toSun.Y, 0.12), 2.4) * now.Bright
	local field = pass("IslandMist", FIELD, 5)
	field.Composite = false
	field.Scale = 0.5
	field:SetMaterialParameter("sun", Rect.new(toSun.X, toSun.Y, toSun.Z, now.Top))
	field:SetMaterialParameter("light", Rect.new(sun.R * strength, sun.G * strength, sun.B * strength, now.Cover))
	field:SetMaterialParameter("air", Rect.new(rim.R * 0.82 * now.Bright, rim.G * 0.86 * now.Bright, rim.B * 0.92 * now.Bright, now.Wisps))
	field:SetMaterialParameter("haze", Rect.new(rim.R, rim.G, rim.B, now.Streaks))
	pass("IslandMistOver", OVER, 6)
end

return IslandMist
