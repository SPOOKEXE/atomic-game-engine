--!strict
-- The air of a cave and the light that fills it: haze, mist that lies on the water, a shaft from a hole in the roof, a
-- bright mouth, and the glow of mushrooms on wet rock.
--
-- The engine draws sixteen lamps at most and they put no shine on wet stone, so these lights are worked out here,
-- in the pass, for as many clusters as a cave has. They are written into the shader when a cave is built.
--
-- `mood`: how thick the haze is, how strong shaft, mist and mouth are. `more`: a soft lamp that goes with Tuft,
-- its place and strength.

local Murk = require(script.Parent.Murk)

local Air = {}

export type Plan = {
	Name: string,
	-- The haze low down and high up, linear light.
	Low: Vector3,
	High: Vector3,
	-- Where the mist lies, how thick a layer it is, and its colour.
	MistAt: number,
	MistHigh: number,
	Mist: Vector3,
	-- Where the light falls in and where it lands, how wide it is there, and its colour.
	ShaftFrom: Vector3,
	ShaftTo: Vector3,
	ShaftWide: number,
	Shaft: Vector3,
	-- Whether it falls in four beams with dust in them, and not as one.
	Beams: boolean?,
	-- How bright the pool is where it lands: on the stone, and in the mist that lies round it.
	Pool: number?,
	-- The bright way out: its middle, its size and its light.
	Mouth: Vector3,
	MouthWide: number,
	MouthLight: Vector3,
	-- How much of that light hangs in the air before it. The rest falls on the stone.
	MouthHaze: number,
	-- Where the cave's air ends, along Z. Behind an opening it would grow thicker with the way, and draw the opening's edge.
	Ends: number?,
	-- How bright it lies on wet ground, drawn out towards the eye, and how hard single wet stones glint.
	MouthShine: number,
	Glint: number,
	-- How bright it stands round Tuft's outline, who is seen against it.
	Rim: number,
	-- How much of the mouth's light comes through a leaf.
	Leaf: number?,
	-- Where the low sun stands before an open mouth, and how strong its picture is: long clouds, a far sea and a crag lie
	-- outside instead of the engine's sky, the haze out there is gold, and the rock round the mouth burns at its edges.
	Sun: Vector3?,
	Blinds: number?,
	-- How bright the sun lies in stripes on the ground before such a mouth.
	Stripes: number?,
	-- What lies behind this Z has the light at its back, and it comes through: the waterfall.
	Behind: number?,
	-- Clusters that glow, and their light.
	Glows: { Vector3 },
	Glow: Vector3,
	-- Whether sky shows through the mouth, and then the cave's air ends there. Without it what no rock covers is far haze.
	Open: boolean,
}

local function vec3(value: Vector3): string
	return string.format("vec3(%.4f, %.4f, %.4f)", value.X, value.Y, value.Z)
end

local SHARED = [[
// How much of the shaft's light reaches `p`: a soft cone with strands along it.
float Shaft(vec3 p) {
	vec3 axis = normalize(SHAFT_TO - SHAFT_FROM);
	vec3 from = p - SHAFT_FROM;
	float along = dot(from, axis);
	float whole = distance(SHAFT_TO, SHAFT_FROM);
	if (along < 0.0) return 0.0;
	vec3 off = from - axis * along;
	float wide = SHAFT_WIDE * mix(0.62, 1.0, clamp(along / whole, 0.0, 1.3));
	float out_ = length(off) / wide;
	if (out_ > 1.0) return 0.0;
	float ends = exp(-max(along - whole, 0.0));
	if (BEAMS) {
		// Four beams through four cracks, none like the next: where each stands across the cone, how thin it is, how strong.
		const vec3 BEAM[4] = vec3[4](vec3(-0.62, 8.0, 0.45), vec3(-0.18, 5.0, 1.25), vec3(0.26, 13.0, 0.6), vec3(0.62, 7.0, 0.85));
		float across = off.x / wide, deep = off.z / wide, sum = 0.0;
		for (int at = 0; at < 4; ++at) {
			float side = (across - BEAM[at].x) * BEAM[at].y;
			float breath = 0.75 + 0.5 * Noise(vec3(float(at) * 7.3, eye.w * 0.25, along * 0.22));
			sum += BEAM[at].z * breath * exp(-side * side);
		}
		return smoothstep(1.0, 0.8, out_) * exp(-deep * deep * 2.0) * sum * ends;
	}
	float strands = 0.55 + 0.9 * Noise(vec3(off.xz / wide * 3.3, eye.w * 0.12));
	return smoothstep(1.0, 0.45, out_) * strands * ends;
}
// 1 where the shaft lands, less the further off: a flat disc, wider than the shaft, for light thrown about by the stone.
float Pool(vec3 p) {
	vec3 off = (p - SHAFT_TO) / (SHAFT_WIDE * vec3(1.35, 0.55, 1.35));
	return exp(-dot(off, off));
}
]]

local MARCH = SHARED .. [[
vec4 Pass(PassInput i) {
	if (mood.x <= 0.0) return vec4(0.0, 0.0, 0.0, 1.0);
	vec3 way = Way(i.UV);
	float stretch = length(way);
	way /= stretch;
	float far = min(i.Depth * stretch, 48.0);
	// Haze of the cave laid over the open sky as well would hide it.
	if (way.z < 0.0) far = min(far, max(ENDS - eye.z, -48.0) / way.z);
	const int STEPS = 26;
	float start = Start(i.UV), before = 0.0, clear = 1.0;
	vec3 light = vec3(0.0);
	// The haze outside is as bright as the sky behind it, and gold round the sun.
	float aside = acos(clamp(dot(way, normalize(SUN_AT - eye.xyz)), -1.0, 1.0));
	vec3 sunny = mix(vec3(0.50, 0.42, 0.44), vec3(1.0, 0.63, 0.35), exp(-aside * aside * 6.0));
	for (int step = 0; step < STEPS; ++step) {
		float along = (float(step) + start) / float(STEPS), ends = float(step + 1) / float(STEPS);
		vec3 p = eye.xyz + way * far * along * (0.4 + 0.6 * along);
		float next = far * ends * (0.4 + 0.6 * ends);
		float cloud = Noise(p * 0.31 + vec3(eye.w * 0.05, 0.0, eye.w * 0.04));
		float haze = mood.x * (0.65 + 0.7 * cloud);
		// Before an open mouth with the sun in it the air is clear, or rock and ground in there lose their shade.
		if (BLINDS > 0.0) haze *= smoothstep(0.0, 2.0, MOUTH.z - p.z);
		// The mist rolls: two sizes of it, drifting past each other.
		float roll = Noise(p * vec3(0.55, 1.1, 0.55) + vec3(eye.w * 0.10, 0.0, -eye.w * 0.07)) * 0.62
			+ Noise(p * vec3(1.6, 2.4, 1.6) - vec3(eye.w * 0.13, eye.w * 0.05, 0.0)) * 0.38;
		float mist = mood.z * exp(-max(p.y - MIST_AT, 0.0) / MIST_HIGH) * smoothstep(0.28, 0.72, roll);
		float lost = 1.0 - exp(-(haze + mist) * (next - before));
		vec3 glow = BLINDS > 0.0 ? sunny : mix(LOW, HIGH, smoothstep(0.0, 9.0, p.y));
		vec3 lit = (glow * haze + (MIST + MOUTH_LIGHT * 0.05 * mood.w) * mist) / max(haze + mist, 1e-5);
		lit += SHAFT_LIGHT * (Shaft(p) * mood.y + Pool(p) * POOL * (0.6 + 0.8 * roll));
		float from = distance(p, MOUTH) / MOUTH_WIDE;
		lit += MOUTH_LIGHT * mood.w * MOUTH_HAZE / (1.0 + from * from * 1.8);
		light += clear * lost * lit;
		clear *= 1.0 - lost;
		before = next;
	}
	return vec4(light, clear);
}
]]

local OVER = SHARED .. [[
// How thick the cloud is at a place on the sky, in radians: below 0 is clear sky. Long banks, far wider than high, that
// lean a little and grow thin with height.
float Bank(vec2 at) {
	vec2 p = at * vec2(4.2, 13.0) + vec2(eye.w * 0.004, 0.0);
	float bent = Noise(vec3(p * vec2(1.7, 1.3), 21.0)) - 0.5;
	p += vec2(0.55 * bent, 0.5 * bent + 0.22 * p.x);
	float sum = 0.56 * Noise(vec3(p, 3.0)) + 0.27 * Noise(vec3(p * vec2(2.1, 2.0) + vec2(5.0, 0.0), 7.0))
		+ 0.12 * Noise(vec3(p * vec2(4.6, 4.1) + vec2(0.0, 3.0), 11.0)) + 0.05 * Noise(vec3(p * vec2(9.7, 8.3), 15.0));
	return sum - 0.40 - 0.55 * max(at.y - 0.12, 0.0);
}
// What is seen through the open mouth: long banks of cloud over a far sea, a crag in the haze, and the low sun, the one
// place that is whiter than the film can hold. `aside` is the angle to the sun.
vec3 World(vec3 look, float aside) {
	vec2 at = vec2(atan(look.x, -look.z), asin(clamp(look.y, -1.0, 1.0)));
	vec3 sun = normalize(SUN_AT - eye.xyz);
	vec2 toSun = vec2(atan(sun.x, -sun.z), asin(sun.y)) - at;
	float gold = exp(-aside * aside * 6.0);
	vec3 pale = mix(vec3(0.50, 0.40, 0.46), vec3(1.0, 0.60, 0.32), gold);
	vec3 colour = mix(pale, vec3(0.13, 0.17, 0.42), smoothstep(0.05, 0.40, at.y));
	float bank = Bank(at);
	// Where the cloud grows thinner towards the sun, its side is lit.
	float lit = clamp(0.42 + (bank - Bank(at + toSun / max(length(toSun), 0.001) * 0.03)) * 4.5, 0.0, 1.0);
	vec3 cloud = mix(vec3(0.30, 0.27, 0.42), mix(vec3(0.80, 0.66, 0.62), vec3(1.0, 0.70, 0.34), gold), lit);
	cloud += vec3(0.5, 0.36, 0.19) * gold * gold * exp(-max(bank, 0.0) * 22.0);
	cloud = mix(pale, cloud, smoothstep(0.0, 0.10, at.y) * 0.8 + 0.2);
	colour = mix(colour, cloud, 0.94 * smoothstep(0.0, 0.10, bank));
	// A crag far out, only a little darker than the haze before it.
	float side = (at.x + 0.09) / 0.075;
	float crag = 0.105 * exp(-side * side * (side > 0.0 ? 2.6 : 0.9)) + 0.016 * (Noise(vec3(at.x * 70.0, 2.0, 5.0)) - 0.5);
	colour = mix(colour, mix(vec3(0.40, 0.36, 0.46), vec3(0.27, 0.27, 0.40), clamp(at.y * 9.0, 0.0, 1.0)), 0.8 * smoothstep(0.0, 0.003, crag - at.y));
	colour = mix(colour, mix(vec3(0.27, 0.30, 0.42), vec3(0.90, 0.62, 0.30), gold), 0.85 * smoothstep(0.004, 0.001, at.y));
	return colour + vec3(1.0, 0.88, 0.66) * 9.0 * exp(-aside * aside * 900.0);
}
// The light round the low sun, which lies over all that stands far off before it.
vec3 Glare(float aside) {
	return vec3(1.0, 0.66, 0.38) * (1.9 * exp(-aside * aside * 110.0) + 0.42 * exp(-aside * aside * 14.0));
}
// Light from one side on wet stone: some of it soft, some a hard shine where the stone's face throws it at us.
vec3 Wet(vec3 albedo, vec3 normal, vec3 look, vec3 toward, float shine) {
	float soft = max(dot(normal, toward), 0.0);
	float hard = pow(max(dot(normal, normalize(toward - look)), 0.0), 22.0) * shine;
	return albedo * soft + vec3(hard);
}
// How much of what stands round a pixel lies far behind it: 0 inside a thing, about a half at its edge.
float Edge(PassInput i) {
	float open = 0.0;
	for (int at = 0; at < 16; ++at) {
		float turned = float(at) * 0.7854 + 0.4 * float(at / 8);
		vec2 way = vec2(cos(turned), sin(turned));
		vec2 uv = Inside(i.UV + way * i.Texel * max(i.PixelsPerUnit * (at < 8 ? 0.022 : 0.05), 1.0), i.Texel);
		// More from above than from below, where the ground is.
		open += smoothstep(0.4, 1.2, Depth(uv) - i.Depth) * (0.7 - 0.3 * way.y);
	}
	return open / 11.2;
}
vec4 Pass(PassInput i) {
	if (mood.x <= 0.0) return vec4(0.0);
	vec3 way = Way(i.UV);
	float stretch = length(way);
	vec3 look = way / stretch;
	float far = i.Depth * stretch;
	vec3 colour = Colour(i.UV).rgb;
	bool sky = IsSky(i.UV);
	if (sky && !OPEN) colour = mix(LOW, HIGH, 0.5);
	float aside = 0.0;
	if (BLINDS > 0.0) {
		aside = acos(clamp(dot(look, normalize(SUN_AT - eye.xyz)), -1.0, 1.0));
		if (sky) colour = mix(colour, World(look, aside), BLINDS);
	}
	if (!sky) {
		vec3 p = eye.xyz + way * i.Depth, normal = Normal(i.UV), albedo = Albedo(i.UV);
		// Dark stone is wet and shines; pale fur does not.
		// Far off a pixel holds many faces, and the shine would only flicker.
		float dark = smoothstep(0.35, 0.08, dot(albedo, vec3(0.333)));
		float shine = GLINT * dark * exp(-far * 0.07);
		vec3 axis = normalize(SHAFT_FROM - SHAFT_TO);
		colour += Wet(albedo, normal, look, axis, shine) * SHAFT_LIGHT * Shaft(p) * mood.y * 2.6;
		colour += SHAFT_LIGHT * Pool(p) * POOL * (albedo * 3.0 + 0.05) * (0.25 + 0.75 * max(normal.y, 0.0));
		vec3 toMouth = MOUTH - p;
		float away = length(toMouth) / MOUTH_WIDE;
		colour += Wet(albedo, normal, look, normalize(toMouth), shine) * MOUTH_LIGHT * mood.w / (1.0 + away * away * 0.5);
		// The mouth again in the wet ground: a mirror so rough that only a long streak is left of it.
		if (MOUTH_SHINE > 0.0 && normal.y > 0.2) {
			vec3 level = normalize(mix(vec3(0.0, 1.0, 0.0), normal, 0.35));
			vec3 back = reflect(look, level);
			if (back.z < -0.05 && p.z > MOUTH.z) {
				vec3 hit = p + back * (MOUTH.z - p.z) / back.z;
				vec2 off = (hit.xy - MOUTH.xy) / (MOUTH_WIDE * vec2(0.55, 0.9));
				float throws = 0.05 + 0.95 * pow(1.0 - max(dot(level, -look), 0.0), 4.0);
				colour += MOUTH_LIGHT * mood.w * MOUTH_SHINE * throws * exp(-dot(off, off)) * dark * smoothstep(0.2, 0.7, normal.y);
			}
		}
		// A leaf against the light glows yellow-green, whichever way it faces.
		if (LEAF > 0.0) {
			float green = smoothstep(1.15, 1.6, albedo.g / max(max(albedo.r, albedo.b), 0.004));
			float through = 0.3 + 0.7 * abs(dot(normal, normalize(toMouth)));
			colour += green * through * albedo * vec3(1.55, 1.25, 0.45) * LEAF * mood.w / (1.0 + away * away * 0.16);
		}
		if (OPEN) {
			// The low sun on wet stone is far brighter than the film can hold. It is let down softly, and is gold.
			float bright = dot(colour, vec3(0.25, 0.6, 0.15));
			vec3 gold = MOUTH_LIGHT * bright * 1.15 / (1.0 + bright * 1.1);
			colour = mix(colour, gold, dark * smoothstep(0.12, 0.6, bright));
		}
		// The low sun comes in between trunks and leaves and lies in long stripes on the ground, drawn out the way it shines.
		if (BLINDS > 0.0 && p.z > MOUTH.z) {
			const vec3 LOW_SUN = normalize(vec3(0.22, 0.30, -0.93));
			vec3 gate = p + LOW_SUN * (MOUTH.z - p.z) / LOW_SUN.z;
			vec2 off = (gate.xy - MOUTH.xy + vec2(2.2, 0.6)) / vec2(3.3, 2.6);
			float open = smoothstep(1.1, 0.7, length(off));
			float gaps = 0.65 * Noise(vec3(gate.x * 2.3, gate.y * 0.6, 3.0)) + 0.35 * Noise(vec3(gate.x * 6.1, gate.y * 1.7, 8.0));
			float falls = max(dot(normal, LOW_SUN), 0.0) * smoothstep(0.25, 0.7, normal.y) * smoothstep(0.5, 0.3, dot(albedo, vec3(0.333)));
			colour += albedo * vec3(1.0, 0.74, 0.40) * open * smoothstep(0.44, 0.58, gaps) * falls * STRIPES * mood.w;
		}
		if (p.z < BEHIND) {
			// Broad bands of thick and thin water that sink, over the fine streaks of the sheet, and spray that stands at the foot.
			float bands = 0.6 * Noise(vec3(p.x * 0.75, p.y * 0.22 + eye.w * 0.9, 4.0)) + 0.4 * Noise(vec3(p.x * 1.9, p.y * 0.5 + eye.w * 1.6, 9.0));
			colour += albedo * MOUTH_LIGHT * mood.w * (0.35 + 1.7 * smoothstep(0.25, 0.75, bands));
			float spray = exp(-max(p.y - MIST_AT, 0.0) / 1.1) * (0.55 + 0.6 * Noise(vec3(p.x * 0.8 + eye.w * 0.15, p.y * 0.9 - eye.w * 0.3, 2.0)));
			colour = mix(colour, MOUTH_LIGHT * 0.42, clamp(spray, 0.0, 0.9));
		}
		// The rock round the mouth burns where the sun stands behind it: its edges first, and the more the nearer to the sun.
		// Only from the height of Tuft's head up: the clear light and shade on the ground would drown.
		if (BLINDS > 0.0) {
			float rim = smoothstep(MOUTH.z + 4.5, MOUTH.z + 1.0, p.z) * smoothstep(MOUTH.y - 1.3, MOUTH.y - 0.2, p.y) * smoothstep(1.2, 2.2, distance(p, more.xyz - vec3(-0.4, 0.8, 1.6)));
			float grazes = pow(1.0 - max(dot(normal, -look), 0.0), 3.0);
			colour += rim * vec3(1.0, 0.58, 0.20) * (0.30 * exp(-aside * aside * 70.0) + (0.03 + albedo) * (0.5 + 5.0 * grazes) * exp(-aside * aside * 9.0));
		}
		// Tuft stands before the light, which catches in the fur all round. `more` is never far from Tuft. Only what is pale takes
		// it: a horn is so thin that all of it counts as edge, and it would go as light as the grass behind it.
		if (RIM > 0.0 && distance(p, more.xyz) < 2.7) {
			float edge = Edge(i);
			float pale = smoothstep(0.12, 0.4, dot(albedo, vec3(0.333)));
			colour += MOUTH_LIGHT * mood.w * RIM * edge * edge * 4.7 * pale * (0.03 + albedo);
		}
		for (int at = 0; at < GLOW_COUNT; ++at) {
			vec3 to = GLOWS[at] - p;
			float near = dot(to, to);
			if (near > 9.0) continue;
			float fade = 1.0 - near / 9.0;
			colour += Wet(albedo * 1.8, normal, look, to / sqrt(near + 1e-4), shine * 1.4) * GLOW * fade * fade / (0.12 + near);
		}
		vec3 toLamp = more.xyz - p;
		float lamp = dot(toLamp, toLamp);
		colour += albedo * (0.35 + 0.65 * max(dot(normal, normalize(toLamp)), 0.0)) * LAMP * more.w / (0.8 + lamp);
	}
	// Dust that hangs in the beams and sinks, on four sheets one behind the other.
	if (BEAMS) {
		for (int sheet = 0; sheet < 4; ++sheet) {
			float along = (SHAFT_TO.z + 1.2 - 0.8 * float(sheet) - eye.z) / look.z;
			if (along <= 0.0 || along > far) continue;
			vec3 q = eye.xyz + look * along;
			vec2 place = q.xy * 2.6 + vec2(0.25 * sin(eye.w * 0.4 + float(sheet)), eye.w * 0.10 + float(sheet) * 5.7);
			vec2 cell = floor(place);
			vec2 off = place - cell - 0.2 - 0.6 * vec2(Hash(vec3(cell, 2.0 + float(sheet))), Hash(vec3(cell, 9.0 + float(sheet))));
			float size = 0.035 + 0.05 * Hash(vec3(cell, 17.0));
			colour += SHAFT_LIGHT * Shaft(q) * mood.y * 0.35 * smoothstep(size, size * 0.3, length(off));
		}
	}
	// The air round a cluster glows too, as far as the nearest place on the way past it.
	for (int at = 0; at < GLOW_COUNT; ++at) {
		vec3 to = GLOWS[at] - eye.xyz;
		float along = clamp(dot(to, look), 0.0, far);
		vec3 off = to - look * along;
		colour += GLOW * 0.011 / (0.05 + dot(off, off)) * exp(-along * 0.06);
	}
	vec4 murk = Gathered(i);
	// The painted sky has its haze in it.
	bool outside = sky || eye.z + way.z * i.Depth < MOUTH.z;
	if (BLINDS > 0.0 && sky) murk = vec4(0.0, 0.0, 0.0, 1.0);
	colour = colour * murk.a + murk.rgb;
	// The glare lies on what is outside. On the ground before the sun it would be a veil.
	if (BLINDS > 0.0 && outside) colour += Glare(aside) * BLINDS;
	return vec4(colour, 1.0);
}
]]

function Air.new(set: string, plan: Plan): Murk.Air
	local glows = {}
	for index, at in plan.Glows do
		glows[index] = vec3(at)
	end
	assert(#glows > 0, `the cave "{plan.Name}" has nothing that glows`)
	local head = table.concat({
		`const vec3 LOW = {vec3(plan.Low)}, HIGH = {vec3(plan.High)}, MIST = {vec3(plan.Mist)};`,
		`const float MIST_AT = {string.format("%.3f", plan.MistAt)}, MIST_HIGH = {string.format("%.3f", plan.MistHigh)};`,
		`const vec3 SHAFT_FROM = {vec3(plan.ShaftFrom)}, SHAFT_TO = {vec3(plan.ShaftTo)}, SHAFT_LIGHT = {vec3(plan.Shaft)};`,
		`const float SHAFT_WIDE = {string.format("%.3f", plan.ShaftWide)}, MOUTH_WIDE = {string.format("%.3f", plan.MouthWide)}, MOUTH_HAZE = {string.format("%.3f", plan.MouthHaze)};`,
		`const float MOUTH_SHINE = {string.format("%.3f", plan.MouthShine)}, GLINT = {string.format("%.3f", plan.Glint)};`,
		`const float POOL = {string.format("%.3f", plan.Pool or 0)};`,
		`const float RIM = {string.format("%.3f", plan.Rim)}, BEHIND = {string.format("%.3f", plan.Behind or -10000)}, LEAF = {string.format("%.3f", plan.Leaf or 0)};`,
		`const vec3 SUN_AT = {vec3(plan.Sun or Vector3.zero)};`,
		`const float ENDS = {string.format("%.3f", plan.Ends or (if plan.Open then plan.Mouth.Z - 1.5 else -10000))};`,
		`const float STRIPES = {string.format("%.3f", plan.Stripes or 0)};`,
		`const bool BEAMS = {if plan.Beams then "true" else "false"};`,
		`const float BLINDS = {string.format("%.3f", plan.Blinds or 0)};`,
		`const vec3 MOUTH = {vec3(plan.Mouth)}, MOUTH_LIGHT = {vec3(plan.MouthLight)}, GLOW = {vec3(plan.Glow)};`,
		"const vec3 LAMP = vec3(0.80, 0.92, 1.0);",
		`const bool OPEN = {if plan.Open then "true" else "false"};`,
		`const int GLOW_COUNT = {#glows};`,
		`const vec3 GLOWS[{#glows}] = vec3[{#glows}]({table.concat(glows, ", ")});`,
		"",
	}, "\n")
	return Murk.new(set, plan.Name, head .. MARCH, head .. OVER)
end

return Air
