--!strict
-- The mist that lies between the ridges, and the light in it.
--
-- The engine's haze is the same everywhere, but this mist lies in the hollows: thick over the lake and the
-- valley's floor, gone at the height of the rim, in banks that drift. Two passes draw it over the finished
-- picture. The first walks along each pixel's line of sight at half the size and adds up what mist lies on
-- it and how much sun reaches it past the two crags, which gives the shafts beside them. The second lays it
-- over the picture and keeps the edges of what stands before it.
--
-- Another pass paints the sky before them: broken banks of cloud, violet where they are thick and bright on
-- the side of the sun, and gold over the horizon where a shot has a sunset. The last pass also lays the soft light
-- round the rings of the flight.
--
-- The film says once a tick where the eye is, in `workspace.TuftEye`; without it the passes stay off.

local Lighting = game:GetService("Lighting")

local Air = {}

local SKY = [[
#pragma parameter vec4 turn = 0, 0, 0, 1
#pragma parameter vec3 sun = 0, 1, 0
#pragma parameter float clock = 0
#pragma parameter vec3 bright = 1.6, 1.25, 0.95
#pragma parameter float cover = 0.5
#pragma parameter vec3 dark = 0.2, 0.19, 0.3
#pragma parameter float glow = 0

float Hash(vec2 p) {
	vec3 q = fract(vec3(p.x, p.y, p.x) * 0.1031);
	q += dot(q, vec3(q.y, q.z, q.x) + 33.33);
	return fract((q.x + q.y) * q.z);
}
float Noise(vec2 p) {
	vec2 cell = floor(p), t = fract(p);
	t = t * t * (3.0 - 2.0 * t);
	return mix(mix(Hash(cell), Hash(cell + vec2(1.0, 0.0)), t.x), mix(Hash(cell + vec2(0.0, 1.0)), Hash(cell + vec2(1.0, 1.0)), t.x), t.y);
}
// Heaps with ragged edges: each octave turned, and drifting a little against the one before.
float Heap(vec2 p, int octaves) {
	float sum = 0.0, share = 0.5;
	for (int k = 0; k < octaves; ++k) {
		sum += share * Noise(p);
		p = vec2(p.x * 1.62 - p.y * 1.2, p.x * 1.2 + p.y * 1.62) + vec2(3.1 + clock * 0.012, 7.7);
		share *= 0.5;
	}
	return sum;
}
float Thick(vec2 p, int octaves) {
	float wide = Noise(p * 0.43 + 11.0);
	return Heap(p, octaves) + 0.34 * (wide - 0.5) - (1.0 - cover);
}
// The rings are drawn before this pass and leave no depth, so their gold is known by its light.
float Gold(vec2 uv) {
	vec3 c = Colour(uv).rgb;
	return smoothstep(1.1, 1.9, c.r) * smoothstep(0.7, 0.6, c.b / max(c.r, 0.01));
}
vec4 Pass(PassInput i) {
	// Over the far sea only the gold of a sunset lies, more and more to its edge.
	bool open = i.Depth >= lighting.View.z * 0.999;
	float sea = open ? 1.0 : smoothstep(700.0, 3000.0, i.Depth) * 0.8;
	if (sea * (open ? 1.0 : glow) <= 0.0) return vec4(0.0);
	vec2 at = (i.UV - 0.5) * vec2(lighting.Target.x * lighting.Target.w, 1.0) / (lighting.View.y * lighting.Target.w);
	vec3 seen = normalize(vec3(at.x, -at.y, -1.0));
	vec3 q = vec3(turn.x, turn.y, turn.z);
	vec3 ray = seen + 2.0 * cross(q, cross(q, seen) + turn.w * seen);
	// Seen from so high the sea ends below the level of the eye. The sky goes on down to it as it is at that level.
	float up = max(ray.y, 0.0);
	if (!open && ray.y > 0.0) return vec4(0.0);
	vec2 flat_ = vec2(ray.x, ray.z);
	vec2 p = flat_ / (up + 0.21) * vec2(1.5, 2.3) + vec2(clock * 0.006, clock * 0.002);
	vec2 way = normalize(vec2(sun.x, sun.z));
	// The banks are higher than they are deep, so what is behind shows its side.
	// Ragged by a finer noise that pushes the coarse one about.
	p += (vec2(Noise(p * 3.1), Noise(p * 3.1 + 40.0)) - 0.5) * 0.22;
	float here = Thick(p, 7);
	float body = smoothstep(0.0, 0.1, here);
	float beside = max(Thick(p + way * 0.13, 5), 0.0) + max(Thick(p + way * 0.38, 4), 0.0);
	float deep = max(here, 0.0);
	float toward = max(dot(ray, sun), 0.0);
	float light = exp(-beside * 5.0) * 0.75 + exp(-deep * 11.0) * 0.35;
	light *= 0.45 + 0.55 * smoothstep(0.1, 0.95, toward);
	vec3 colour = mix(dark, bright, clamp(light, 0.0, 1.0));
	// Thin edges before the sun glow.
	colour += bright * exp(-deep * 16.0) * pow(toward, 10.0) * 0.8;
	// High thin streaks over the gaps.
	float streak = smoothstep(0.5, 0.85, Noise(vec2(p.x * 1.1 + p.y * 0.4, p.y * 4.6) + Noise(p * 2.0) * 1.3)) * 0.35;
	float share = mix(streak, 0.96, body);
	colour = mix(bright * (0.5 + 0.4 * toward), colour, clamp(body / max(share, 0.01), 0.0, 1.0));
	// At the horizon everything goes into the light there.
	share *= smoothstep(0.0, 0.1, up);
	// A sunset: the sky over the horizon burns gold round the place of the sun, wider than it is high, and the
	// clouds before it only at their thin edges and undersides.
	float aside = acos(clamp(dot(normalize(flat_), way), -1.0, 1.0));
	float fire = glow * exp(-aside * aside * 1.9) * exp(-up * 3.0) * sea;
	vec3 gold = mix(vec3(1.5, 0.7, 0.3), vec3(4.2, 2.9, 1.4), smoothstep(0.2, 1.0, fire));
	colour += gold * fire * exp(-deep * 5.0) * 0.5;
	float burns = clamp(fire * (1.0 - 0.6 * body), 0.0, 0.92);
	float all = 1.0 - (1.0 - share) * (1.0 - burns);
	colour = mix(colour, gold, burns / max(all, 0.01));
	return vec4(colour, all * (1.0 - Gold(i.UV)));
}
]]

local WALK = [[
#pragma parameter vec4 turn = 0, 0, 0, 1
#pragma parameter vec3 eye = 0, 200, 0
#pragma parameter float clock = 0
#pragma parameter vec3 sun = 0, 1, 0
#pragma parameter float amount = 1
#pragma parameter float rise = 26

float Hash(vec2 p) {
	vec3 q = fract(vec3(p.xyx) * 0.1031);
	q += dot(q, q.yzx + 33.33);
	return fract((q.x + q.y) * q.z);
}
float Noise(vec2 p) {
	vec2 cell = floor(p), t = fract(p);
	t = t * t * (3.0 - 2.0 * t);
	return mix(mix(Hash(cell), Hash(cell + vec2(1, 0)), t.x), mix(Hash(cell + vec2(0, 1)), Hash(cell + vec2(1, 1)), t.x), t.y);
}
// How much sun comes past a crag: a tower round `middle`, soft at its edge the farther off it is.
float Past(vec3 at, vec2 middle, float radius, float top) {
	vec2 way = normalize(sun.xz), to = middle - at.xz;
	float along = dot(to, way);
	if (along < 0.0) return 1.0;
	float off = abs(to.x * way.y - to.y * way.x);
	float over = at.y + along * sun.y / max(length(sun.xz), 0.01) - top;
	float soft = 6.0 + along * 0.05;
	return max(smoothstep(-soft, soft, off - radius), smoothstep(-soft, soft, over));
}
// The cloud at the foot of the fall, a soft ball of it: how much it hides.
float Spray(vec3 ray, float depth) {
	vec3 to = vec3(129.4, 97.6, -262.0) - eye;
	float away = dot(to, ray) / dot(ray, ray);
	if (away < 1.0) return 0.0;
	vec3 off = (to - ray * away) / vec3(7.5, 5.0, 9.0);
	float puff = 0.55 + 0.9 * Noise(vec2(off.x + off.z, off.y) * 2.6 + vec2(0.0, clock * 0.55)) * Noise(vec2(off.z - off.x, off.y) * 5.0 + vec2(3.0, clock * 0.8) + 0.5);
	return min(0.85 * exp(-dot(off, off) * 1.6) * puff, 0.85) * smoothstep(-4.0, 5.0, depth - away);
}
// Low thin banks that lie on the far third of the lake and never near the eye, so the water stays clear under
// the flight: how much they hide.
float Lying(vec3 ray, float depth) {
	float away = (97.2 - eye.y) / min(ray.y, -0.001);
	if (ray.y > -0.01 || away < 0.0 || away > 400.0) return 0.0;
	vec2 p = eye.xz + ray.xz * away;
	vec2 round_ = (p - vec2(97.0, -248.0)) / vec2(50.0, 68.0);
	vec2 q = p + vec2(0.5, -0.3) * clock;
	float bank = Noise(q * vec2(0.022, 0.034) + 3.7) * 0.62 + Noise(q * 0.075) * 0.26 + Noise(q * 0.21) * 0.12;
	float hides = smoothstep(0.38, 0.95, bank) * smoothstep(1.06, 0.7, length(round_)) * smoothstep(-256.0, -286.0, p.y) * smoothstep(25.0, 60.0, away);
	// What stands in a bank goes into it softly.
	return hides * smoothstep(-0.5, 5.0, depth - away) * (0.45 + 0.3 * Noise(q * 0.13 + 9.0));
}
vec4 Pass(PassInput i) {
	vec2 at = (i.UV - 0.5) * vec2(lighting.Target.x * lighting.Target.w, 1.0) / (lighting.View.y * lighting.Target.w);
	vec3 seen = vec3(at.x, -at.y, -1.0);
	vec3 ray = seen + 2.0 * cross(turn.xyz, cross(turn.xyz, seen) + turn.w * seen);
	float depth = min(i.Depth, 2600.0);
	float before = 0.0, thick = 0.0, lit = 0.0;
	const int STEPS = 16;
	float start = fract(52.9829189 * fract(dot(floor(i.UV * lighting.Output.xy), vec2(0.06711056, 0.00583715))));
	for (int step = 0; step < STEPS; ++step) {
		float share = float(step + 1) / float(STEPS);
		float after = depth * share * share;
		vec3 p = eye + ray * mix(before, after, 0.25 + 0.5 * start);
		float inland = 950.0 + p.x * 0.5 + p.z * 0.87;
		float floor_ = 95.0 * smoothstep(-10.0, 620.0, inland);
		float up = p.y - floor_;
		vec2 drift = p.xz + vec2(1.6, -0.9) * clock;
		float bank = Noise(drift * 0.0085 + p.y * 0.006) * 0.65 + Noise(drift * 0.023 - p.y * 0.013) * 0.35;
		// The banks have tops of their own, so ridges stand out of them one behind the other.
		float high = rise * (0.45 + 1.5 * bank);
		float here = exp(-max(up, 0.0) / high) * smoothstep(0.18, 0.72, bank + 0.25 * exp(-max(up, 0.0) / 14.0));
		here *= smoothstep(-160.0, 200.0, inland) * (after - before);
		float light = Past(p, vec2(118.0, -520.0), 92.0, 268.0) * Past(p, vec2(-98.0, -405.0), 40.0, 200.0);
		light = mix(light, 1.0, smoothstep(0.35, 0.7, sun.y));
		float veil = exp(-thick * 0.0075 * amount);
		thick += here;
		lit += here * light * veil;
		before = after;
	}
	float total = max((1.0 - exp(-thick * 0.0075 * amount)) / (0.0075 * amount), 1e-3);
	return vec4(1.0 - exp(-thick * 0.0075 * amount), clamp(lit / total, 0.0, 1.0), i.Depth, 1.0 - (1.0 - Lying(ray, i.Depth)) * (1.0 - Spray(ray, i.Depth)));
}
]]

local LAY = [[
#pragma image TuftValleyMist
#pragma parameter vec4 turn = 0, 0, 0, 1
#pragma parameter vec3 eye = 0, 100000, 0
#pragma parameter float far = 3000
#pragma parameter vec3 cool = 0.4, 0.46, 0.55
#pragma parameter float east = 0 // where the sun stands: its height follows from these two
#pragma parameter vec3 warm = 0.95, 0.8, 0.66
#pragma parameter float south = 0
//RINGS

// The light round the rings of the flight. It is worked out here and not drawn with them, for this pass and the sky's
// come after them and would lie over anything so faint.
vec3 Shine(vec3 ray, float depth) {
	vec3 sum = vec3(0.0);
	for (int k = 0; k < RINGS; ++k) {
		float ahead = dot(PLACE[k] - eye, WAY[k]) / dot(ray, WAY[k]);
		if (ahead < 1.0 || ahead > min(depth, 300.0)) continue;
		float off = abs(length(eye + ray * ahead - PLACE[k]) - RADIUS);
		// A far ring keeps a glow of some pixels, and one that the eye is about to pass gives up its own.
		float wide = max(0.2, ahead * 0.007);
		sum += (vec3(1.5, 0.95, 0.25) * exp(-off * off / (wide * wide)) + vec3(0.55, 0.3, 0.06) * exp(-off / (wide * 3.0))) * smoothstep(1.0, 9.0, ahead);
	}
	return sum;
}

// The rings are drawn before this pass and leave no depth, so their gold is known by its light.
float Gold(vec2 uv) {
	vec3 c = Colour(uv).rgb;
	return smoothstep(1.1, 1.9, c.r) * smoothstep(0.7, 0.6, c.b / max(c.r, 0.01));
}
vec4 Pass(PassInput i) {
	// Only the half-size pixels that see the same thing as this one count.
	vec2 texel = i.Texel * 2.0;
	vec3 mist = vec3(0.0);
	float sum = 1e-4;
	for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
		vec4 near = texture(passImage0, clamp(i.UV + vec2(x, y) * texel, texel, 1.0 - texel) * lighting.ImageScale0.xy);
		float same = exp(-abs(near.z - i.Depth) / (0.04 * i.Depth + 0.2) * 3.0) + 1e-3;
		mist += near.xyw * same;
		sum += same;
	}
	mist /= sum;
	vec2 at = (i.UV - 0.5) * vec2(lighting.Target.x * lighting.Target.w, 1.0) / (lighting.View.y * lighting.Target.w);
	vec3 seen = vec3(at.x, -at.y, -1.0);
	vec3 along = seen + 2.0 * cross(turn.xyz, cross(turn.xyz, seen) + turn.w * seen);
	vec3 ray = normalize(along);
	vec3 sun = vec3(east, sqrt(max(1.0 - east * east - south * south, 0.0)), south);
	float toward = max(dot(ray, sun), 0.0);
	float glow = 0.25 + 0.75 * pow(toward, 3.0);
	vec3 colour = mix(cool, warm, clamp(mist.y * glow * 1.15, 0.0, 1.0)) * (0.82 + 0.3 * mist.y);
	float share = mist.x * 0.94;
	// Far off, the land goes into the light of the sky round the sun.
	if (i.Depth < lighting.View.z * 0.999) {
		// The sea has no edge against the sky then.
		float haze = (1.0 - exp(-pow(i.Depth / far, 1.5))) * (0.5 + 0.4 * pow(toward, 5.0));
		colour = mix(colour, mix(mix(cool * 1.5, warm, 0.5), warm * 1.1, pow(toward, 3.0)), haze / max(haze + share, 1e-3));
		share = 1.0 - (1.0 - share) * (1.0 - haze);
	}
	// The banks on the lake catch the light of the whole sky and are nearly white from every side.
	float lies = mist.z * (1.0 - share);
	colour = mix(colour, mix(cool * 1.95, warm * 0.9, 0.42), lies / max(lies + share, 1e-3));
	share += lies;
	share *= 1.0 - 0.85 * Gold(i.UV);
	// Light is added to what is there: over the smallest share this pass can lay it on with.
	float least = max(share, 0.02);
	return vec4((colour * share + Shine(along, i.Depth)) / least, least);
}
]]

type Kit = { Sky: any, Walk: any, Lay: any }
local kit: Kit? = nil
local home = CFrame.identity
local flying = false
-- Where the eye is in the set's space.
local place = Vector3.zero

-- Without the flight there are no rings: seen from so far off they give no light.
local function light(lay: any)
	lay:SetMaterialParameter("eye", if flying then place else Vector3.yAxis * 100000)
end

local function pass(name: string, source: string, order: number): any
	local shader = Instance.new("ShaderScript")
	shader.Name = name
	shader.Source = source
	shader.Parent = Lighting
	local made: any = Instance.new("RenderPass")
	made.Name = `{name}Pass`
	made.Shader = name
	made.Stage = Enum.PassStage.Transparent
	made.Order = order
	made.Enabled = false
	made.Parent = Lighting
	return made
end

-- `rings` are the hoops of the flight in the set's space, `radius` is their size.
function Air.Build(origin: CFrame, rings: { CFrame }, radius: number)
	home = origin
	local places, ways = {}, {}
	for index, ring in rings do
		local at, way = ring.Position, ring.LookVector
		places[index] = string.format("vec3(%.3f, %.3f, %.3f)", at.X, at.Y, at.Z)
		ways[index] = string.format("vec3(%.4f, %.4f, %.4f)", way.X, way.Y, way.Z)
	end
	local known = string.format(
		"const int RINGS = %d;\nconst float RADIUS = %.3f;\nconst vec3 PLACE[%d] = vec3[%d](%s);\nconst vec3 WAY[%d] = vec3[%d](%s);",
		#rings, radius, #rings, #rings, table.concat(places, ", "), #rings, #rings, table.concat(ways, ", ")
	)
	local sky = pass("TuftValleySky", SKY, 9)
	local walk, lay = pass("TuftValleyWalk", WALK, 10), pass("TuftValleyLay", (string.gsub(LAY, "//RINGS", known)), 11)
	walk.Composite = false
	walk.Output = "TuftValleyMist"
	walk.Scale = 0.5
	kit = { Sky = sky, Walk = walk, Lay = lay }
	local function here()
		local on = workspace:GetAttribute("TuftSet") == "Valley"
		sky.Enabled = on
		walk.Enabled = on
		lay.Enabled = on
	end
	workspace:GetAttributeChangedSignal("TuftSet"):Connect(here)
	here()
	-- The eye is made by the film after the sets are built.
	local function follow(eye: Instance)
		local function see()
			local frame = eye:GetAttribute("Frame")
			-- On a cut the eye may be told before the set is, with the passes still off, so it is not they that say
			-- whether the sky is seen.
			if typeof(frame) ~= "CFrame" or workspace:GetAttribute("TuftSet") ~= "Valley" then
				return
			end
			local own = home:ToObjectSpace(frame)
			local axis, angle = own:ToAxisAngle()
			local half = axis * math.sin(angle / 2)
			local turn = Rect.new(half.X, half.Y, half.Z, math.cos(angle / 2))
			sky:SetMaterialParameter("turn", turn)
			walk:SetMaterialParameter("turn", turn)
			walk:SetMaterialParameter("eye", own.Position)
			lay:SetMaterialParameter("turn", turn)
			place = own.Position
			light(lay)
		end
		eye:GetAttributeChangedSignal("Frame"):Connect(see)
		see()
	end
	local eye = workspace:FindFirstChild("TuftEye")
	if eye ~= nil then
		follow(eye)
	else
		local waiting: RBXScriptConnection
		waiting = workspace.ChildAdded:Connect(function(child: Instance)
			if child.Name == "TuftEye" then
				waiting:Disconnect()
				follow(child)
			end
		end)
	end
end

-- How a shot's mist looks: where the sun is, how much mist there is, metres in which it thins out going up,
-- its colour in the shade and in the sun, the distance over which land goes into the light, and the sky: how
-- much of it the clouds take, their colour in the sun and in the shade, which stretch of cloud it is, and how
-- strongly the horizon burns round the sun, 0 when left out. `Rings` is for the shot in which the rings are there.
export type Weather = { Sun: Vector3, Amount: number, Rise: number, Cool: Vector3, Warm: Vector3, Far: number, Cover: number, Bright: Vector3, Dark: Vector3, Sky: number, Glow: number?, Rings: boolean? }

local start = 0

-- Puts a shot's mist on.
function Air.Wear(weather: Weather)
	local now = kit
	if now == nil then
		return
	end
	local sun = weather.Sun.Unit
	start = weather.Sky
	flying = weather.Rings == true
	-- The eye is told before the shot puts its mist on.
	light(now.Lay)
	now.Sky:SetMaterialParameter("sun", sun)
	now.Sky:SetMaterialParameter("cover", weather.Cover)
	now.Sky:SetMaterialParameter("bright", weather.Bright)
	now.Sky:SetMaterialParameter("dark", weather.Dark)
	now.Sky:SetMaterialParameter("glow", weather.Glow or 0)
	now.Walk:SetMaterialParameter("sun", sun)
	now.Walk:SetMaterialParameter("amount", weather.Amount)
	now.Walk:SetMaterialParameter("rise", weather.Rise)
	now.Lay:SetMaterialParameter("east", sun.X)
	now.Lay:SetMaterialParameter("south", sun.Z)
	now.Lay:SetMaterialParameter("cool", weather.Cool)
	now.Lay:SetMaterialParameter("warm", weather.Warm)
	now.Lay:SetMaterialParameter("far", weather.Far)
end

function Air.Step(seconds: number)
	local now = kit
	if now ~= nil then
		now.Walk:SetMaterialParameter("clock", seconds)
		now.Sky:SetMaterialParameter("clock", start + seconds)
	end
end

return Air
