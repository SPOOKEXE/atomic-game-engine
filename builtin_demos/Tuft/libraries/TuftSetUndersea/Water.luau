--!strict
-- The water of the sea set. There is none: it is murk that glows from above, shafts of light that lean and
-- wander in it, and the net of light that waves throw on whatever lies below them.
--
-- `mood`: how thick the murk is, how strong the shafts are, how strong the net of light, and how bright all is.
-- `more.x`: how light the deep is, 0 to 1: a bright shallow place has no dark below.
-- `more.y`: how far the light on things comes from before them, along Z; the shafts keep to their own way.
-- No thing in it may be seen against another colour than this water's: what is far away has to end in it.

local Murk = require(script.Parent.Parent.TuftSetCave.Murk)

local Water = {}

-- Metres from the sea bed up to the waves.
Water.SURFACE = 9

local SEA = [[
const float SURFACE = 9.0;
// The way to the sun, for the shafts; the look's own sun stands there as well.
const vec3 SUN = normalize(vec3(0.58, 0.76, -0.28));
const vec3 GLOW = vec3(0.13, 0.60, 0.43);
// The sun's own light in the shafts and in the net on the ground: evening, as warm as GLOW is cold and just as bright.
const vec3 EVENING = vec3(0.29, 0.565, 0.32);
const vec3 DEEP = vec3(0.005, 0.026, 0.023);
const vec3 BRIGHT = vec3(0.170, 0.900, 0.660);
// The same for the shallow place, below and above.
const vec3 PALE_LOW = vec3(0.060, 0.200, 0.155);
const vec3 PALE = vec3(0.240, 0.660, 0.520);
// The place on the waves that the light at `p` came in by.
vec2 Entry(vec3 p) { return p.xz + SUN.xz / SUN.y * (SURFACE - p.y); }
float Waves(vec2 at, float time) {
	float a = Noise(vec3(at * vec2(0.55, 0.3) + vec2(time * 0.06, 0.0), time * 0.11));
	float b = Noise(vec3(at * vec2(1.7, 1.1) - vec2(time * 0.09, 0.0), time * 0.17 + 7.0));
	return smoothstep(0.46, 0.76, a * 0.7 + b * 0.3);
}
// What the water itself looks like from inside, along a way that meets nothing.
vec3 Beyond(vec3 way, vec3 from) {
	float up = clamp(way.y * 0.5 + 0.5, 0.0, 1.0);
	vec3 water = mix(DEEP, BRIGHT, smoothstep(0.3, 0.76, up));
	return mix(water, mix(PALE_LOW, PALE, smoothstep(0.25, 0.8, up)), more.x) + GLOW * 0.26 * pow(max(dot(way, SUN), 0.0), 5.0);
}
]]

local MARCH = SEA .. [[
vec4 Pass(PassInput i) {
	if (mood.w <= 0.0) return vec4(0.0, 0.0, 0.0, 1.0);
	vec3 way = Way(i.UV);
	float stretch = length(way);
	way /= stretch;
	float far = min(i.Depth * stretch, 30.0);
	const int STEPS = 22;
	float start = Start(i.UV), before = 0.0, clear = 1.0;
	vec3 light = vec3(0.0);
	vec3 water = Beyond(way, eye.xyz);
	float ahead = 0.55 + 0.75 * pow(max(dot(way, SUN), 0.0), 3.0);
	for (int step = 0; step < STEPS; ++step) {
		// Closer steps near the eye, where the murk still lets things through.
		float along = (float(step) + start) / float(STEPS);
		float at = far * along * (0.35 + 0.65 * along);
		float next = min(far * (float(step + 1) / float(STEPS)) * (0.35 + 0.65 * float(step + 1) / float(STEPS)), far);
		vec3 p = eye.xyz + way * at;
		if (p.y > SURFACE) break;
		float down = SURFACE - p.y;
		float cloud = 0.62 + 0.76 * Noise(p * vec3(0.23, 0.34, 0.23) + vec3(eye.w * 0.05, 0.0, eye.w * 0.03));
		// Clear for the first metres, so that Tuft stands before the murk and not in it.
		float thick = mood.x * cloud * (0.08 + 0.92 * smoothstep(2.2, 9.0, at));
		float lost = 1.0 - exp(-thick * (next - before));
		float shaft = Waves(Entry(p), eye.w) * exp(-down * 0.10);
		light += clear * lost * (water * (0.6 + 0.4 * exp(-down * 0.25)) + EVENING * shaft * mood.y * ahead);
		clear *= 1.0 - lost;
		before = next;
	}
	return vec4(light, clear);
}
]]

local OVER = SEA .. [[
// The net of bright lines that waves throw on the ground below: the borders between drifting cells.
float Net(vec2 at, float time) {
	vec2 cell = floor(at), inside = at - cell;
	float first = 9.0, second = 9.0;
	for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
		vec2 beside = vec2(x, y);
		float turn_ = Hash(vec3(cell + beside, 3.0)) * 6.283;
		vec2 middle = beside + 0.5 + 0.38 * vec2(sin(time * 0.9 + turn_), cos(time * 0.7 + turn_ * 1.7));
		float apart = distance(middle, inside);
		second = min(second, max(first, apart));
		first = min(first, apart);
	}
	float line = 1.0 - smoothstep(0.0, 0.26, second - first);
	return line * line;
}
vec4 Pass(PassInput i) {
	if (mood.w <= 0.0) return vec4(0.0);
	vec3 way = Way(i.UV);
	float stretch = length(way);
	float far = i.Depth * stretch;
	vec3 colour = Colour(i.UV).rgb;
	if (IsSky(i.UV) || far > 60.0) {
		vec3 look = way / stretch;
		colour = Beyond(look, eye.xyz);
		// The waves from below: bright where they lean towards the sky.
		if (look.y > 0.02) {
			vec2 at = (eye.xyz + look * (SURFACE - eye.y) / look.y).xz;
			float wave = Noise(vec3(at * 0.8, eye.w * 0.5)) * 0.6 + Noise(vec3(at * vec2(2.1, 1.5), eye.w * 0.8)) * 0.4;
			colour += GLOW * smoothstep(0.45, 0.8, wave) * smoothstep(0.05, 0.6, look.y) * 0.7;
		}
	} else {
		vec3 p = eye.xyz + way * i.Depth;
		float down = max(SURFACE - p.y, 0.0);
		float upward = clamp(dot(Normal(i.UV), SUN) * 0.8 + 0.2, 0.0, 1.0);
		// What the light does not reach is lit by the water alone, and has its colour.
		float lit = smoothstep(-0.25, 0.65, dot(Normal(i.UV), normalize(vec3(SUN.xy, more.y))));
		colour *= mix(vec3(0.42, 0.80, 0.70), vec3(1.0, 1.0, 0.96), lit);
		vec2 at = Entry(p);
		float net = Net(at * 1.25 + 1.4 * vec2(Noise(vec3(at * 0.8, eye.w * 0.2)), Noise(vec3(at * 0.8, eye.w * 0.2 + 9.0))), eye.w);
		colour += Albedo(i.UV) * EVENING * (net * 2.2 + Waves(at, eye.w) * 0.6) * mood.z * upward * exp(-down * 0.05);
		// Water takes the red first.
		colour *= exp(-far * vec3(0.060, 0.014, 0.018));
	}
	vec4 murk = Gathered(i);
	return vec4((colour * murk.a + murk.rgb) * mood.w, 1.0);
}
]]

function Water.new(): Murk.Air
	return Murk.new("Undersea", "Undersea", MARCH, OVER)
end

return Water
