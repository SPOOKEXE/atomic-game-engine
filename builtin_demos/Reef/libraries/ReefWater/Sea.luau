--!strict
-- The sea as the eye sees it from inside: what the water takes from the light of things and what it adds, shafts of
-- sun that lean in it, the net of light on all that lies below, and the waves from underneath.
--
-- Four passes over the lit scene. `Shade` looks down from the sun and says how deep the light gets before rock stops
-- it. `March` walks from the eye through that and gathers the shafts, at half the size. `Over` puts everything
-- together. `Finish` runs over the finished picture at full size and breaks up its bands.
-- All of it moves by the clock of the film, so a shot that is held stands still. A `WaterBody` goes by the world's
-- clock and has one veil for all ways one can look, which is why there is none.

local Lighting = game:GetService("Lighting")

local Ground = require(script.Parent.Parent.ReefBed.Ground)

local Sea = {}

-- The way to the sun under water, for shafts and shadows alike: from the front left of the lane.
Sea.Sun = Vector3.new(-0.30, 0.86, -0.42).Unit

-- Light of the sun and of the water around, as the lighting of the scene has them.
Sea.Direct = 1.65
Sea.Around = Color3.new(0.23, 0.33, 0.39)

-- Metres of the sea that the shade covers, from side to side.
local SHADE = 84

local function f(value: number): string
	return string.format("%.4f", value)
end
local function v3(value: Vector3): string
	return `vec3({f(value.X)}, {f(value.Y)}, {f(value.Z)})`
end

local HEAD = [[
#pragma parameter vec4 film = 0, 0, 0, 0
const vec3 SUN = ]] .. v3(Sea.Sun) .. [[;
const float DIRECT = ]] .. f(Sea.Direct * Sea.Sun.Y) .. [[;
const vec3 AROUND = vec3(]] .. `{f(Sea.Around.R)}, {f(Sea.Around.G)}, {f(Sea.Around.B)}` .. [[);
const float SHADE = ]] .. f(SHADE) .. [[;
// Share of light that a metre of water takes from what is seen through it.
const vec3 TAKES = vec3(0.080, 0.033, 0.026);
float Hash(vec2 p) {
	vec3 q = fract(p.xyx * vec3(0.1031, 0.1030, 0.0973));
	q += dot(q, q.yzx + 33.33);
	return fract((q.x + q.y) * q.z);
}
float Hash3(vec3 p) {
	p = fract(p * vec3(0.1031, 0.1030, 0.0973));
	p += dot(p, p.yxz + 33.33);
	return fract((p.x + p.y) * p.z);
}
// 0 to 1, smooth, about one hill a metre.
float Noise(vec3 p) {
	vec3 cell = floor(p), g = fract(p);
	g = g * g * (3.0 - 2.0 * g);
	return mix(
		mix(mix(Hash3(cell), Hash3(cell + vec3(1, 0, 0)), g.x), mix(Hash3(cell + vec3(0, 1, 0)), Hash3(cell + vec3(1, 1, 0)), g.x), g.y),
		mix(mix(Hash3(cell + vec3(0, 0, 1)), Hash3(cell + vec3(1, 0, 1)), g.x), mix(Hash3(cell + vec3(0, 1, 1)), Hash3(cell + vec3(1, 1, 1)), g.x), g.y),
		g.z
	);
}
// Where on the waves the light at `p` came in.
vec2 Entry(vec3 p) { return p.xz - SUN.xz / SUN.y * p.y; }
]]

-- How many metres down the light gets that enters the sea at each place round the eye.
local function shadeSource(): string
	local heads: { string }, sizes: { string } = {}, {}
	-- The large ones. What a small rock hides is finer than this shade can show.
	local large = table.clone(Ground.Heads)
	table.sort(large, function(a: any, b: any)
		return a.Size.X * a.Size.Z > b.Size.X * b.Size.Z
	end)
	for index = 1, math.min(#large, 30) do
		local head = large[index]
		table.insert(heads, v3(head.At))
		table.insert(sizes, v3(head.Size + Vector3.one * 0.25))
	end
	-- Where the shelf of the wall ends, every 5 metres along it.
	local edges: { string } = {}
	for z = -70, 50, 5 do
		local x = -16
		while x > -34 and Ground.Rock(x, -5.5, z) > 0 do
			x -= 0.4
		end
		table.insert(edges, f(x))
	end
	return HEAD
		.. `const int HEADS = {#heads};\nconst vec3 AT[HEADS] = vec3[]({table.concat(heads, ", ")});\n`
		.. `const vec3 SIZE[HEADS] = vec3[]({table.concat(sizes, ", ")});\n`
		.. `const float EDGE[{#edges}] = float[]({table.concat(edges, ", ")});\n`
		.. [[
vec4 Pass(PassInput i) {
	vec2 at = film.yz + (i.UV - 0.5) * SHADE;
	vec3 from = vec3(at.x, 0.0, at.y);
	float deep = 60.0;
	for (int index = 0; index < HEADS; ++index) {
		vec3 o = (from - AT[index]) / SIZE[index], d = -SUN / SIZE[index];
		float a = dot(d, d), b = dot(o, d), under = b * b - a * (dot(o, o) - 1.0);
		if (under > 0.0) deep = min(deep, (-b - sqrt(under)) / a * SUN.y);
	}
	// The shelf, and the ring of the arch.
	for (int step = 0; step < 20; ++step) {
		float down = 3.8 + float(step) * 0.45;
		vec3 p = from - SUN * (down / SUN.y);
		float along = clamp((p.z + 70.0) / 5.0, 0.0, 23.99);
		if (step > 0 && p.x < mix(EDGE[int(along)], EDGE[int(along) + 1], fract(along))) deep = min(deep, down);
		vec3 q = vec3(p.x + 2.4, p.y + 12.2, p.z + 30.5);
		float ring = sqrt(q.x * q.x * 0.82 + q.y * q.y) - 6.6;
		if (sqrt(ring * ring + q.z * q.z * 0.62) < 1.85) deep = min(deep, down);
	}
	return vec4(deep, 0.0, 0.0, 1.0);
}
]]
end

local MARCH = "#pragma image reefshade\n" .. HEAD .. [[
// Lines where two sheets of hills that drift apart are equally high: they join, part and thicken as light under
// waves does.
float Lines(vec2 at, float time, float wide) {
	float apart = Noise(vec3(at + vec2(time * 0.21, 0.0), time * 0.23)) - Noise(vec3(at.yx * 1.13 - vec2(time * 0.17, 4.0), time * 0.19 + 9.0));
	return 1.0 / (1.0 + apart * apart / (wide * wide));
}
vec4 Pass(PassInput i) {
	vec3 way = CameraRay(i.UV), eye = CameraPosition(), ahead = CameraRay(vec2(0.5));
	float far = min(i.Depth / max(dot(way, ahead), 0.1), 46.0);
	if (way.y > 0.001) far = min(far, -eye.y / way.y);
	const int STEPS = 26;
	// Another start for each pixel of a square of four by four, which `Over` evens out.
	ivec2 cell = ivec2(i.UV * lighting.Output.xy) & 3;
	float start = (float((cell.x * 5 + cell.y * 7 + cell.x * cell.y * 3) & 15) + 0.5) / 16.0;
	float before = 0.0, shafts = 0.0, open = 0.0, whole = 0.0;
	for (int step = 0; step < STEPS; ++step) {
		// Closer steps near the eye.
		float share = (float(step) + start) / float(STEPS), next = float(step + 1) / float(STEPS);
		float at = far * share * (0.3 + 0.7 * share);
		next = far * next * (0.3 + 0.7 * next);
		vec3 p = eye + way * at;
		vec2 entry = Entry(p);
		float down = max(-p.y, 0.0);
		vec2 on = (entry - film.yz) / SHADE + 0.5;
		float deep = any(lessThan(on, vec2(0.01))) || any(greaterThan(on, vec2(0.99))) ? 60.0 : reefshade(on).r;
		float lit = 1.0 - smoothstep(-0.35, 0.35, down - deep);
		float weight = exp(-at * 0.045) * (next - before);
		float soft = 0.10 + down * 0.006;
		float beam = Lines(entry * vec2(0.62, 0.50), film.x, soft) * 0.7 + Lines(entry * 0.21 + 7.0, film.x * 0.6, 0.16) * 0.55;
		beam *= smoothstep(0.38, 1.0, beam);
		shafts += lit * beam * weight * exp(-down * 0.055) * smoothstep(0.0, 1.5, at);
		open += lit * weight;
		whole += weight;
		before = next;
	}
	return vec4(shafts, open / max(whole, 1e-4), 0.0, 1.0);
}
]]

local OVER = "#pragma image reefshade\n#pragma image reefshafts\n" .. HEAD .. [[
// What the water itself sends back along a way that meets nothing, from an eye so far down.
vec3 Blue(vec3 way, float down) {
	float up = way.y;
	vec3 level = vec3(0.010, 0.104, 0.270);
	vec3 water = mix(level, vec3(0.003, 0.025, 0.098), smoothstep(0.0, -0.75, up));
	water = mix(water, vec3(0.036, 0.27, 0.49), smoothstep(-0.05, 0.85, up));
	// The side of the sun is brighter.
	float to = max(dot(way, SUN), 0.0);
	water += vec3(0.05, 0.16, 0.17) * to * to * to;
	return water * exp(-down * vec3(0.05, 0.022, 0.012));
}
// The borders between cells that drift and change: a net that is thickest where three of them meet.
float Cells(vec2 at, float time, float wide) {
	vec2 cell = floor(at), inside = at - cell;
	float first = 9.0, second = 9.0;
	for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
		vec2 beside = vec2(x, y);
		float turn = Hash(cell + beside) * 6.2832;
		vec2 off = beside + 0.5 + 0.40 * vec2(sin(time * 0.9 + turn), cos(time * 0.73 + turn * 1.7)) - inside;
		float apart = dot(off, off);
		second = min(second, max(first, apart));
		first = min(first, apart);
	}
	float line = max(1.0 - (sqrt(second) - sqrt(first)) / wide, 0.0);
	return line * line * line;
}
// The light that waves throw on what lies `down` metres under them, 1 on average.
float Net(vec2 at, float down, float time, float far) {
	// The deeper, the wider the net and the softer its threads.
	float size = 1.0 / (0.62 + 0.070 * down), wide = 0.34 + 0.010 * down;
	vec2 on = at * size + 0.42 * vec2(Noise(vec3(at * size * 1.3, time * 0.4)), Noise(vec3(at.yx * size * 1.3 + 5.0, time * 0.37)));
	float broad = Cells(on, time, wide), fine = Cells(on.yx * 1.83 + vec2(time * 0.07, 3.7), time * 1.3, wide * 1.25);
	float net = broad * 1.25 + fine * 0.45 + broad * fine * 2.0;
	// Long waves gather it here and thin it there.
	float swell = Noise(vec3(at * 0.16 + time * 0.05, time * 0.12));
	float light = mix(0.66, 0.60 + net * 1.55, smoothstep(0.18, 0.75, swell) * 0.68 + 0.32);
	// Ripples draw a net of their own, which only a close look can tell apart.
	if (far < 6.0) light *= mix(1.0, 0.68 + 1.9 * Cells(on.yx * 3.1 + vec2(1.3, time * 0.1), time * 1.5, 0.36), smoothstep(6.0, 2.5, far));
	return light;
}
// The slope of the waves, which run at the lens from the open sea. Waves too fine for the pixel are left out.
vec2 Slope(vec2 at, float time, float pixel) {
	vec2 slope = vec2(0.0);
	float turn = 0.4, wave = 7.5, steep = 0.062;
	for (int index = 0; index < 9; ++index) {
		vec2 way = vec2(cos(turn), sin(turn));
		float k = 6.2832 / wave;
		slope += way * cos(dot(way, at) * k + time * sqrt(9.8 * k) * 0.8 + float(index) * 2.1) * steep * (1.0 - smoothstep(0.15, 0.5, pixel / wave));
		turn += 2.4;
		wave *= 0.67;
		steep *= 0.97;
	}
	return slope;
}
// The sky and the sun over the sea.
vec3 Sky(vec3 way) {
	vec3 air = normalize(vec3(SUN.x * 1.333, sqrt(max(1.0 - 1.777 * dot(SUN.xz, SUN.xz), 0.01)), SUN.z * 1.333));
	float to = max(dot(way, air), 0.0);
	return mix(vec3(0.55, 0.80, 1.0), vec3(0.17, 0.40, 0.80), clamp(way.y, 0.0, 1.0))
		+ vec3(1.0, 0.95, 0.84) * (smoothstep(0.9972, 0.9988, to) * 40.0 + pow(to, 220.0) * 4.0 + pow(to, 16.0) * 0.45);
}
// The waves from below: a round window of sky, and round it a mirror of the deep.
vec3 Waves(vec3 from, vec3 way, float far) {
	vec2 at = from.xz + way.xz * far;
	float pixel = far * lighting.Target.w / max(lighting.View.y * lighting.Target.w, 0.1) / max(way.y, 0.05);
	// Waves of the wind are no pattern: each place bends the rows of its own.
	vec2 bent = at + 0.8 * vec2(Noise(vec3(at * 0.7, film.x * 0.3)), Noise(vec3(at.yx * 0.7 + 7.0, film.x * 0.3)));
	vec2 slope = Slope(bent, film.x, pixel) * (0.6 + 0.8 * Noise(vec3(at * 0.23 + 3.0, film.x * 0.1)));
	vec3 down = normalize(vec3(slope.x, -1.0, slope.y));
	vec3 out_ = refract(way, down, 1.333);
	float facing = clamp(-dot(way, down), 0.0, 1.0);
	vec3 back = reflect(way, down);
	// The mirror shows blue water, and the pale floor where it looks steeply down.
	vec3 mirror = Blue(vec3(back.x, min(back.y, -0.02), back.z), 2.0) * 1.25 + vec3(0.02, 0.10, 0.12) * smoothstep(-0.3, -0.8, back.y);
	if (dot(out_, out_) < 0.5) return mirror;
	float bend = pow(1.0 - clamp(-dot(out_, down), 0.0, 1.0), 5.0);
	return mix(Sky(out_), mirror, 0.02 + 0.98 * bend) ;
}
// The shafts here, from the pixels that show things about as far away.
vec4 Gathered(PassInput i) {
	vec4 sum = vec4(0.0);
	float whole = 0.0;
	vec2 step = 1.0 / lighting.Target.xy;
	for (int y = -1; y <= 1; y += 2) for (int x = -1; x <= 1; x += 2) {
		vec2 uv = clamp(i.UV + step * 2.0 * vec2(x, y), step, 1.0 - step);
		float share = 1.0 / (0.02 + abs(Depth(uv) - i.Depth) / max(i.Depth, 0.1));
		sum += reefshafts(uv) * share;
		whole += share;
	}
	return sum / whole;
}
vec4 Pass(PassInput i) {
	vec3 way = CameraRay(i.UV), eye = CameraPosition();
	float far = i.Depth / max(dot(way, CameraRay(vec2(0.5))), 0.1), under = max(-eye.y, 0.0);
	float leaves = way.y > 0.001 ? under / way.y : 1e5;
	vec3 colour;
	if (far < leaves && !IsSky(i.UV)) {
		colour = Colour(i.UV).rgb;
		vec3 p = eye + way * far, normal = Normal(i.UV), albedo = Albedo(i.UV);
		float down = max(-p.y, 0.0), facing = max(dot(normal, SUN), 0.0);
		// How much of the light here is the sun's: what is brighter than the water alone would make it.
		const vec3 EVEN = vec3(0.3, 0.5, 0.2);
		float seen = dot(colour, EVEN) / max(dot(albedo, EVEN), 0.02), sun = DIRECT * facing;
		float share = clamp((seen - dot(AROUND, EVEN)) / max(sun, 0.05), 0.0, 1.0) * smoothstep(0.0, 0.15, facing);
		share *= sun / max(sun + dot(AROUND, EVEN), 0.05);
		// A slit of sun shows under the edge of a rock that stands on the sand. Far under what stops the light there is none.
		vec2 on = (Entry(p) - film.yz) / SHADE + 0.5;
		float stopped = any(lessThan(on, vec2(0.01))) || any(greaterThan(on, vec2(0.99))) ? 0.0 : smoothstep(1.0, 2.0, down - reefshade(on).r);
		colour = mix(colour, min(colour, albedo * AROUND * 1.25), stopped);
		share *= 1.0 - stopped;
		float net = Net(Entry(p), down, film.x, far);
		colour *= max(1.0 + share * (net - 1.0) * exp(-far * 0.02), 0.0) * mix(vec3(1.0), vec3(1.09, 1.0, 0.88), share);
		// Sand throws light back up at what hangs over it.
		colour += albedo * vec3(0.17, 0.19, 0.16) * smoothstep(0.35, -0.9, normal.y) * exp(-max(p.y + 12.6, 0.0) * 0.28);
		// The way of the light down to here.
		colour *= exp(-down * vec3(0.016, 0.006, 0.006));
	} else {
		far = min(leaves, 400.0);
		colour = way.y > 0.001 ? Waves(eye, way, far) : vec3(0.0);
	}
	vec3 left = exp(-TAKES * far);
	vec4 shafts = Gathered(i);
	vec3 water = Blue(way, under) * mix(0.42, 1.0, shafts.g);
	// Light goes on mostly the way it came, so shafts shine towards the sun.
	float to = max(dot(way, SUN), 0.0);
	water *= 1.0 - left;
	water += vec3(0.17, 0.53, 0.70) * shafts.r * (0.013 + 0.075 * to * to * to);
	colour = colour * left + water;
	// Fine silt hangs low over the sand.
	float low = max(eye.y + 12.7, 0.0), high = max(eye.y + way.y * min(far, 60.0) + 12.7, 0.0);
	float silt = abs(way.y) > 0.002 ? (exp(-low / 0.55) - exp(-high / 0.55)) * 0.55 / way.y : exp(-low / 0.55) * min(far, 60.0);
	// None over the drop, where the sand is far down.
	silt = 1.0 - exp(-max(silt, 0.0) * 0.045 * smoothstep(36.0, 26.0, eye.x + way.x * min(far, 12.0)));
	colour = mix(colour, (Blue(vec3(way.x, 0.25, way.z), under) + vec3(0.05, 0.07, 0.06)) * mix(0.4, 1.0, shafts.g), silt);
	return vec4(colour, 1.0);
}
]]

-- Grains finer than one step of the screen's 256, where smooth water would show steps.
local FINISH = [[
#pragma parameter vec4 film = 0, 0, 0, 0
float Grain(vec2 p, float turn) {
	return fract(52.9829189 * fract(dot(p + 5.588238 * turn, vec2(0.06711056, 0.00583715))));
}
vec4 Pass(PassInput i) {
	vec3 colour = Colour(i.UV).rgb;
	vec2 pixel = floor(i.UV * lighting.Output.xy);
	float turn = floor(mod(film.x * 24.0, 64.0));
	vec3 grain = vec3(Grain(pixel, turn), Grain(pixel + 31.0, turn), Grain(pixel + 67.0, turn)) - 0.5;
	// A little darker to the corners, as a lens is under water.
	vec2 off = i.UV - 0.5;
	colour *= 1.0 - 0.42 * dot(off, off);
	// What the tone curve takes from strong colours.
	colour = mix(vec3(dot(colour, vec3(0.2126, 0.7152, 0.0722))), colour, 1.1);
	return vec4(max(colour + grain * (0.0015 + colour * 0.022), 0.0), 1.0);
}
]]

local passes: { RenderPass } = {}

function Sea.Make()
	for index, kind in { "Shade", "March", "Over", "Finish" } do
		local shader = Instance.new("ShaderScript")
		shader.Name = `ReefSea{kind}`
		shader.Source = if kind == "Shade" then shadeSource() elseif kind == "March" then MARCH elseif kind == "Over" then OVER else FINISH
		shader.Parent = Lighting
		local pass = Instance.new("RenderPass")
		pass.Name = shader.Name
		pass.Shader = shader.Name
		pass.Stage = Enum.PassStage.Transparent
		pass.Order = 10 + index
		pass.Composite = index > 2
		if kind == "Shade" then
			pass.Scale = 0.25
			pass.Output = "reefshade"
		elseif kind == "March" then
			pass.Scale = 0.5
			pass.Output = "reefshafts"
		elseif kind == "Finish" then
			pass.ScreenFixed = true
		end
		pass.Parent = Lighting
		passes[index] = pass
		task.delay(3, function()
			if shader.CompileError ~= "" then
				warn(`{shader.Name}: {shader.CompileError}`)
			end
		end)
	end
end

function Sea.Step(clock: number, eye: Vector3)
	-- The shade goes along with the eye, a metre at a time so that its cells stay where they are.
	local entry = Vector3.new(eye.X - Sea.Sun.X / Sea.Sun.Y * eye.Y, 0, eye.Z - Sea.Sun.Z / Sea.Sun.Y * eye.Y)
	local film = Rect.new(clock, math.round(entry.X), math.round(entry.Z), 0)
	for _, pass in passes do
		pass:SetMaterialParameter("film", film)
	end
end

return Sea
