--!strict
-- How a school swims, for the vertex shader. Where a fish is depends on nothing but the second it is, so the
-- shader can ask for the moments before and after too, and it finds from them where the fish heads, how it leans
-- and how its body bends.
--
-- Every point of a school's mesh carries its fish's numbers in the three free rows:
--
-- | Row | x, y, z, w |
-- |---|---|
-- | 0 | its place in the school, and a number from 0 to 1 of its own |
-- | 1 | its length in metres, its pace in metres a second, its kind, and how it swims: `Swim.Stream`, `Mill` or `Hover` |
-- | 2 | four numbers that mean what the way of swimming says |
--
-- Stream: the place is metres to the right, up and behind the head of the school, along a bent line that begins at
-- the part, leaves along its -Z and ends at `finish`. Row 2: how far it weaves, the length of the line, how much
-- the fins at its sides do of the work, and how steady it is.
--
-- Mill: the place is the angle round the middle, the angle round the ring, and how far out from the ring's heart.
-- Row 2: radius of the ring, half its thickness, half its height, and how much wider it is at the top.
--
-- Hover: the place is metres from the part. Row 2: how far it darts, the seconds between two darts, the angle it
-- faces between them, and how much it wriggles. Its pace says how unlike the others it faces, 0 to 1.

local Look = require(script.Parent.Parent.ReefKit.Look)

local Swim = {}

Swim.Stream, Swim.Mill, Swim.Hover = 0, 1, 2

Swim.Vertex = [[
// Stream: where the line bends, from the part in metres, and how far ahead of the part it bends first. Others: a third
// place like `fear`.
#pragma parameter vec4 bend = 0, 0, 0, 0
// Where the line ends, from the part in metres, and the second.
#pragma parameter vec4 finish = 0, 0, -15, 0
// Two places that fish keep away from, and by how many metres.
#pragma parameter vec4 fear = 0, 0, 0, 0
#pragma parameter vec4 other = 0, 0, 0, 0

// The engine takes this one function to every stage that moves points, and nothing beside it.
void Vertex(inout VertexInput v) {
	#define OWN(seed, salt) fract(sin((seed) * 91.7 + (salt) * 37.3) * 4375.85)
	vec3 place = v.Attribute[0].xyz;
	float seed = v.Attribute[0].w, size = v.Attribute[1].x, pace = v.Attribute[1].y, kind = v.Attribute[1].z, mode = v.Attribute[1].w;
	vec4 set = v.Attribute[2];
	float part = floor(v.UV.x + 0.001), side = sign(v.Rest.x);
	const float H = 0.12;
	// Where the fish is, a moment before and after now too.
	vec3 spots[3];
	float yaws[3], pulse = 0.0, beats = 0.0;
	for (int moment = 0; moment < 3; moment++) {
		float t = finish.w + (float(moment) - 1.0) * H;
		vec3 at;
		yaws[moment] = 0.0;
		if (mode < 0.5) {
			// It gains and falls back a little, so that neighbours change.
			float along = pace * t - place.z + set.x * 1.6 * sin(t * (0.23 + 0.2 * OWN(seed, 1.0)) + seed * 40.0) * (1.0 - set.w);
			float s = along / set.y, k = clamp(s, 0.0, 1.0), n = 1.0 - k;
			vec3 b = TurnToWorld(v.Rotation, vec3(0.0, 0.0, -bend.w)), c = bend.xyz, d = finish.xyz;
			vec3 go = 3.0 * (n * n * b + 2.0 * n * k * (c - b) + k * k * (d - c));
			at = 3.0 * n * n * k * b + 3.0 * n * k * k * c + k * k * k * d + go * (s - k);
			vec3 across = normalize(cross(go, vec3(0.0, 1.0, 0.0))), over = normalize(cross(across, go));
			float slow = t * (0.45 + 0.3 * OWN(seed, 2.0));
			vec2 weave = set.x * vec2(sin(slow + seed * 50.0) + 0.4 * sin(slow * 2.3 + seed * 9.0),
				0.6 * sin(slow * 0.83 + seed * 71.0) + 0.3 * sin(slow * 1.9 + seed * 23.0));
			at += across * (place.x + weave.x) + over * (place.y + weave.y);
		} else if (mode < 1.5) {
			float ring = place.y + t * (0.06 + 0.07 * OWN(seed, 3.0));
			float off = place.z * (1.0 + 0.12 * sin(t * 0.5 + seed * 60.0)), high = off * sin(ring);
			float wide = set.x * (1.0 + set.w * high) + set.y * off * cos(ring);
			// Those outside have further to go, and they do not quite keep up.
			float turn = place.x + t * pace / set.x * (0.92 + 0.16 * OWN(seed, 4.0));
			float y = high * set.z + 0.35 * sin(turn * 2.0 + t * 0.2);
			// The whole ring sways like a rope.
			vec3 sway = vec3(sin(t * 0.21 + y * 0.28), 0.0, cos(t * 0.17 + y * 0.23)) * 0.09 * set.x;
			at = sway + vec3(cos(turn) * wide, y, sin(turn) * wide);
		} else {
			// Between two darts it stands in the water. It turns first, then goes.
			float every = set.y * (0.75 + 0.5 * seed), count = t / every + OWN(seed, 5.0) * 7.0;
			float turn = floor(count), u = (count - turn) * every, quick = min(every * 0.62, 1.1);
			vec3 last = vec3(OWN(seed, turn - 1.0), OWN(seed + 0.31, turn - 1.0), OWN(seed + 0.67, turn - 1.0)) * 2.0 - 1.0;
			vec3 next = vec3(OWN(seed, turn), OWN(seed + 0.31, turn), OWN(seed + 0.67, turn)) * 2.0 - 1.0;
			float go = smoothstep(0.1, quick, u);
			vec3 leap = next - last;
			float still = set.z + pace * (0.5 * sin(t * 0.13 + seed * 3.0) + (OWN(seed, 6.0) - 0.5) * 1.6);
			float way = atan(leap.x, -leap.z) - still;
			way -= 6.2831853 * floor(way / 6.2831853 + 0.5);
			float hard = smoothstep(0.0, 0.18, u) * (1.0 - smoothstep(quick * 0.75, quick + 0.5, u));
			yaws[moment] = still + clamp(way, -1.9, 1.9) * hard * smoothstep(0.0, 0.5, length(leap.xz)) + set.w * 0.35 * sin(t * 2.6 + seed * 30.0);
			if (moment == 1) { pulse = hard; beats = 3.0 * go + t * 1.1; }
			vec3 drift = vec3(sin(t * 0.9 + seed * 70.0), sin(t * 1.27 + seed * 33.0), cos(t * 0.8 + seed * 51.0)) * 0.12;
			at = place + (mix(last, next, go) * vec3(1.0, 0.7, 1.0) + drift) * set.x;
			// The swell takes them all to and fro.
			at += vec3(0.02, 0.01, 0.06) * sin(t * 0.85 + place.x * 0.2 + place.z * 0.1);
		}
		at += v.Origin;
		// Out of the balls. Far from them nothing moves, and no two places fall together.
		for (int which = 0; which < (mode < 0.5 ? 2 : 3); which++) {
			vec4 ball = which == 0 ? fear : which == 1 ? other : bend;
			if (ball.w <= 0.0) continue;
			vec3 off = at - ball.xyz + vec3(0.001, 0.002, 0.0);
			float far = length(off), wide = ball.w * (0.8 + 0.5 * seed);
			at = ball.xyz + off * (pow(far * far * far + wide * wide * wide, 1.0 / 3.0) / far);
		}
		spots[moment] = at;
	}
	float t = finish.w;
	vec3 at = spots[1], ahead, lean, go = (spots[2] - spots[0]) / (2.0 * H);
	float phase, strong, arc, flap = 0.0;
	if (mode < 1.5) {
		vec3 pull = (spots[2] + spots[0] - 2.0 * at) / (H * H);
		float speed = max(length(go), 0.05);
		ahead = go / speed;
		pull -= ahead * dot(pull, ahead);
		lean = clamp(pull * 0.35, vec3(-0.6), vec3(0.6));
		// One beat takes a fish two thirds of its length further.
		phase = 6.2831853 * (pace * t / (0.66 * size) + seed * 9.0);
		vec3 across = normalize(cross(ahead, vec3(0.0, 1.0, 0.0)));
		arc = clamp(dot(pull, across) / (speed * speed) * size, -0.9, 0.9);
		// A wrasse or a parrotfish rows with the fins at its sides and hardly bends.
		flap = mode < 0.5 ? set.z : 0.0;
		strong = 0.075 * (1.0 - 0.75 * flap);
		// It rolls a little by itself, and more in a crowd that goes round: that is what makes a ball of jacks glitter.
		lean += across * (mode < 0.5 ? 0.12 : 0.24) * sin(t * 1.1 + seed * 44.0);
	} else {
		float climb = clamp(go.y / max(size * 6.0, 0.3), -0.75, 0.75) + 0.12 * sin(t * 0.7 + seed * 20.0);
		float yaw = yaws[1];
		ahead = vec3(sin(yaw) * cos(climb), sin(climb), -cos(yaw) * cos(climb));
		arc = clamp((yaws[2] - yaws[0]) * 0.8, -0.8, 0.8);
		lean = vec3(0.0);
		phase = 6.2831853 * (beats + seed * 9.0);
		strong = 0.03 + 0.07 * pulse + 0.05 * set.w;
		flap = 0.75 * (1.0 - pulse);
	}
	vec3 up = normalize(vec3(0.0, 1.0, 0.0) + lean - ahead * dot(vec3(0.0, 1.0, 0.0) + lean, ahead));
	vec3 right = normalize(cross(ahead, up));
	vec3 p = v.Rest, n = v.RestNormal;
	float back = p.z + 0.5, out_ = max(v.UV.y, 0.0);
	// Fins at the sides fold back at speed and row when it stands.
	if (part > 3.5 && part < 4.5) {
		float row = sin(t * (mode > 1.5 ? 11.0 : 7.5) * (0.8 + 0.4 * seed) + seed * 30.0);
		p.x += side * out_ * (flap * (0.035 + 0.05 * row) - 0.05 * (1.0 - flap));
		p.y += out_ * flap * 0.05 * cos(t * 7.5 * (0.8 + 0.4 * seed) + seed * 30.0);
	}
	// Soft fins ripple at their edge.
	if (part > 0.5 && part < 3.5) p.x += 0.012 * out_ * out_ * sin(phase * 0.5 + back * 16.0 + p.y * 14.0);
	// A wave runs down the body and grows towards the tail, and the head gives a little against it.
	float grow = 0.12 + 0.05 * (1.0 - back) + 0.95 * back * back, wave = phase - back * 5.2;
	float swing = strong * grow * sin(wave) + 0.5 * arc * p.z * p.z;
	float slope = strong * (1.9 * back * sin(wave) - 5.2 * grow * cos(wave)) + arc * p.z;
	slope = clamp(slope, -1.0, 1.0);
	float turn = inversesqrt(1.0 + slope * slope);
	vec3 local = vec3(p.x * turn + swing, p.y, p.z - p.x * slope * turn);
	vec3 facing = vec3(n.x + n.z * slope, n.y, n.z - n.x * slope);
	v.Position = at + size * (right * local.x + up * local.y - ahead * local.z);
	v.Normal = normalize(right * facing.x + up * facing.y - ahead * facing.z);
	v.Attribute[0] = vec4(back, v.Rest.y, v.UV);
	v.Attribute[1] = vec4(kind, seed, size, v.Rest.x);
	// How much light reaches it. Deep in a ball the others are in the way, more so further down.
	float light = mode > 0.5 && mode < 1.5 ? mix(0.42, 1.0, smoothstep(0.35, 1.0, place.z + 0.35 * sin(place.y))) : 1.0;
	v.Attribute[2] = vec4(ahead, light);
	v.Attribute[3] = vec4(up, 0.0);
}
]]

-- The same for a school that is anywhere on a ball, as a part or as a point of an `InstanceGroup`: up is its own +Y, and
-- `finish`, `bend` and `other` are places from it as it is turned. It goes by the world's clock, with `finish.w` for seconds
-- more. A point's `Value` is that of `Look.Grown`, with 28 seconds more for each of its own number. `eye` has the place of the
-- eye in the world, to which the fish make room, and how many metres from it one has shrunk to nothing.
Swim.Round = Look.Changed(Swim.Vertex, {
	{ "#pragma parameter vec4 fear = 0, 0, 0, 0", "#pragma parameter vec4 eye = 0, 0, 0, 1000000" },
	{
		"	vec3 place = v.Attribute[0].xyz;",
		[[
	vec3 off_ = eye.xyz - v.Origin;
	vec4 shy = vec4(dot(off_, TurnToWorld(v.Rotation, vec3(1.0, 0.0, 0.0))), dot(off_, TurnToWorld(v.Rotation, vec3(0.0, 1.0, 0.0))),
		dot(off_, TurnToWorld(v.Rotation, vec3(0.0, 0.0, 1.0))), dot(off_, off_) < 400.0 ? 1.6 : 0.0);
]] .. Look.Grown .. [[
	float began = finish.w + floor(word_ / 1024.0) * 28.125;
	vec3 place = v.Attribute[0].xyz;]],
	},
	{ "which == 0 ? fear :", "which == 0 ? shy :" },
	{ "TurnToWorld(v.Rotation, vec3(0.0, 0.0, -bend.w))", "vec3(0.0, 0.0, -bend.w)" },
	{ "at += v.Origin;", "" },
	{ "float t = finish.w + (float(moment)", "float t = v.Time + began + (float(moment)" },
	{ "float t = finish.w;", "float t = v.Time + began;\n	grown *= 1.0 - smoothstep(0.7, 1.0, length(spots[1] - shy.xyz) / eye.w);" },
	{
		"v.Position = at + size * (right * local.x + up * local.y - ahead * local.z);",
		"v.Position = v.Origin + TurnToWorld(v.Rotation, at + size * grown * (right * local.x + up * local.y - ahead * local.z));",
	},
	{
		"v.Normal = normalize(right * facing.x + up * facing.y - ahead * facing.z);",
		"v.Normal = TurnToWorld(v.Rotation, normalize(right * facing.x + up * facing.y - ahead * facing.z));",
	},
	{ "vec4(ahead, light)", "vec4(TurnToWorld(v.Rotation, ahead), light)" },
	{ "vec4(up, 0.0)", "vec4(TurnToWorld(v.Rotation, up), 0.0)" },
})

return Swim
