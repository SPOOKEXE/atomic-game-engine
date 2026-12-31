--!strict
-- How animals move, for the vertex shader. A whole herd is one mesh, and each point of its `InstanceGroup` says in one
-- number what its animal does: how it goes, and how far its legs have turned. Nothing else is sent.
--
-- How it goes is a place on one line, so an animal comes from any gait to any other by those between:
--
-- | Place | Walker | Bird | Swimmer |
-- |---|---|---|---|
-- | 0 | lies | sits | |
-- | 0.2 | feeds with its head down | feeds | |
-- | 0.4 | stands and looks about | the same | hangs still |
-- | 0.6 | walks | walks | swims |
-- | 0.8 | trots | beats its wings, or trots without `Air` | swims fast |
-- | 1 | gallops | glides, or runs without `Air` | flees |
--
-- A foot on the ground goes back as fast as the body goes on, by whole turns of `stride` metres, so it stands still. The
-- joints follow from where the foot is.

local Rig = {}

Rig.Lies, Rig.Feeds, Rig.Stands, Rig.Walks, Rig.Trots, Rig.Runs = 0, 0.2, 0.4, 0.6, 0.8, 1
Rig.Flaps, Rig.Glides = 0.8, 1

-- The number the shader takes for each rig.
Rig.Kinds = { Legs = 0, Bird = 1, Snake = 2, Fish = 3, Whale = 4, Swarm = 5 }

-- How it goes and how far its legs are round, both 0 to 1, as the `Value` of a point.
function Rig.Pack(gait: number, turn: number): number
	return (math.floor(gait * 127 + 0.5) * 256 + math.floor(turn % 1 * 256)) / 32767
end

-- Metres of one turn of the legs at a place on the line. The shader has the same.
function Rig.Stride(stride: { number }, gait: number): number
	local walk, trot, run = stride[1], stride[2], stride[3]
	if gait <= 0.6 then
		return walk * (0.8 + 0.2 * math.max((gait - 0.4) / 0.2, 0))
	elseif gait <= 0.8 then
		return walk + (trot - walk) * (gait - 0.6) / 0.2
	end
	return trot + (run - trot) * (gait - 0.8) / 0.2
end

-- The place on the line for a speed, from standing on.
function Rig.Gait(speed: { number }, metres: number): number
	local walk, trot, run = speed[1], speed[2], speed[3]
	if metres <= walk then
		return 0.4 + 0.2 * metres / walk
	elseif metres <= trot then
		return 0.6 + 0.2 * (metres - walk) / (trot - walk)
	end
	return math.min(0.8 + 0.2 * (metres - trot) / (run - trot), 1)
end

Rig.Vertex = [[
#pragma parameter vec4 stride = 1.2, 2.2, 3.6, 0.1 // metres of one turn of the legs at a walk, a trot and a gallop, and how high a foot is lifted
#pragma parameter vec4 pose = 1.2, -0.6, 0.4, 0    // the neck's turn to feed, the head's, how far it sinks to lie, and which rig: `Coat.Values` packs it
#pragma parameter vec4 sky = 0, 1, 0, 400          // the way up here, and where it is no longer drawn
#pragma parameter vec4 look = 0, 0.1, 0.8, 0       // of the coat, see `Coat`

// The engine takes this one function to every stage that moves points, and nothing beside it.
void Vertex(inout VertexInput v) {
	#define TURN(d, c, s) vec2((d).x * (c) - (d).y * (s), (d).y * (c) + (d).x * (s))
	#define TIMES(a, b) vec2((a).x * (b).x - (a).y * (b).y, (a).x * (b).y + (a).y * (b).x)
	#define BACK(a, b) vec2((a).x * (b).x + (a).y * (b).y, (a).x * (b).y - (a).y * (b).x)
	vec4 one = v.Attribute[1], two = v.Attribute[2], three = v.Attribute[3];
	float word = floor(v.Value * 32767.0 + 0.5), go = floor(word / 256.0) / 127.0, turn = mod(word, 256.0) / 256.0;
	float part = one.x, own = v.Random, t = v.Time, hops = mod(floor(pose.w / 8.0), 2.0), rig = mod(floor(pose.w), 8.0), bow = fract(pose.w), hips = v.UV.y;
	float size = one.w > 1e-4 ? length(v.Rest) / one.w : 1.0;
	vec3 q = v.Rest / size, n = v.RestNormal, rest = q;
	// Shares of what it does.
	float lies = 1.0 - smoothstep(0.0, 0.2, go), feeds = clamp(1.0 - abs(go - 0.2) / 0.2, 0.0, 1.0);
	float goes = smoothstep(0.4, 0.45, go), a = clamp((go - 0.4) / 0.2, 0.0, 1.0), b = clamp((go - 0.6) / 0.2, 0.0, 1.0);
	float c = clamp((go - 0.8) / 0.2, 0.0, 1.0), stands = (1.0 - goes) * (1.0 - lies);
	bool bird = rig > 0.5 && rig < 1.5, wings = bird && mod(floor(pose.w / 16.0), 2.0) < 0.5;
	// The wings are open before the feet leave the ground, and the legs go back once they have.
	float flies = wings ? smoothstep(0.62, 0.69, go) : 0.0, trails = wings ? smoothstep(0.73, 0.79, go) : 0.0, glides = wings ? c : 0.0, rolls = 0.02 * floor(pose.w / 32.0);
	if (wings) c = 0.0;
	float metres = mix(mix(stride.x * (0.8 + 0.2 * a), stride.y, b), stride.z, c), round_ = 6.2831853 * turn;

	if (rig < 1.5) {
		// How far down the head is: a bird pecks, and looks up a little in between.
		float dips = bird ? feeds * (0.6 + 0.4 * smoothstep(-0.2, 0.6, sin(t * 3.1 + own * 50.0 + 2.0 * sin(t * 0.7 + own * 9.0)))) : feeds;
		if (v.Random <= 0.0) dips = feeds;
		// It bows about its hips, or about the hind ones.
		vec2 bows = vec2(cos(bow * dips), -sin(bow * dips)), pin = vec2(hips, bird ? 0.0 : 0.5 * hips);
		// The trunk: it sinks to lie, and it heaves at a gallop.
		float sink = -pose.z * lies, heave = 0.0, pitch = 0.0;
		vec2 middle = vec2(two.x, 0.0);
		if (rig < 0.5) {
			heave = -0.012 * metres * goes * (1.0 - c) + metres * (0.006 * sin(round_ * 2.0) * goes * (1.0 - c) + 0.016 * sin(round_ - 1.0) * c);
			pitch = 0.075 * c * sin(round_ + 0.6);
		} else heave = 0.012 * metres * sin(round_ * 2.0) * goes * (1.0 - flies);
		if (hops > 0.0) {
			// Up while no foot is down, nose first.
			float leap = clamp((turn - 0.42) / 0.58, 0.0, 1.0) * goes * (1.0 - flies);
			heave = 3.0 * stride.w * sin(3.14159 * leap);
			pitch = -0.22 * sin(6.2831853 * leap) * (bird ? 0.0 : 1.0);
		}
		// A breath, and weight that goes from one side to the other.
		float breath = stands * sin(t * 1.4 + own * 40.0);
		if (part < 0.5) {
			q += n * 0.004 * breath * (1.0 - one.y);
			float nod = (0.05 * goes * (1.0 - c) * sin(round_ * 2.0 + 0.8) - 0.12 * c * sin(round_ + 0.4)) * (bird ? 1.0 - flies : 1.0);
			// It looks about in glances and holds each for a while.
			float beat = t * 0.23 + own * 17.0, step_ = floor(beat);
			float last = fract(sin(step_ * 12.9898 + own * 78.2) * 43758.5), next = fract(sin((step_ + 1.0) * 12.9898 + own * 78.2) * 43758.5);
			float glance = (mix(last, next, smoothstep(0.0, 0.16, fract(beat))) * 2.0 - 1.0) * (0.75 * stands * (1.0 - feeds) + 0.35 * lies);
			glance += feeds * 0.22 * sin(t * 0.37 + own * 30.0);
			float down = pose.x * dips - 0.10 * last * stands + nod;
			float forward = 2.0 * fract(look.x) * flies;
			if (bird) down = mix(down, 0.0, flies) + forward;
			float back = pose.y * dips + feeds * 0.03 * sin(t * 5.0 + own * 60.0) - forward;
			if (three.w < 0.0) {
				// A large ear fans: it swings out from its foot for a few beats, its edge behind the rest.
				vec3 d = q - three.xyz;
				float fans = smoothstep(-0.35, 0.35, sin(t * 0.41 + own * 90.0)), side = sign(three.x);
				float s = three.w * side * (0.30 * fans * (0.6 + sin(t * 2.6 + own * 40.0 - 1.4 * abs(d.z) / max(hips, 0.1))) - 0.25 * c);
				d.xz = TURN(d.xz, cos(s), sin(s));
				n.xz = TURN(n.xz, cos(s), sin(s));
				q = three.xyz + d;
			}
			// A small one flicks about its own.
			if (three.w > 0.0) {
				float flick = sin(t * 0.9 + own * 90.0 + sign(three.x) * 2.0);
				float s = 0.5 * three.w * smoothstep(0.93, 1.0, flick) * sin(t * 26.0) + 0.5 * c;
				vec3 d = q - three.xyz;
				d.yz = TURN(d.yz, cos(s), sin(s));
				n.yz = TURN(n.yz, cos(s), sin(s));
				q = three.xyz + d;
			}
			// The head turns on the neck, and then the neck, bit by bit from the withers on.
			vec2 root = vec2(two.z, two.w), d = q.yz - root;
			float s = -back * one.z;
			d = TURN(d, cos(s), sin(s));
			n.yz = TURN(n.yz, cos(s), sin(s));
			q.yz = root + d;
			s = glance * 0.6 * one.z;
			vec2 e = vec2(q.x, q.z - two.w);
			e = TURN(e, cos(s), sin(s));
			n.xz = TURN(n.xz, cos(s), sin(s));
			q.xz = vec2(0.0, two.w) + e;
			root = two.xy;
			s = -down * one.y;
			d = q.yz - root;
			d = TURN(d, cos(s), sin(s));
			n.yz = TURN(n.yz, cos(s), sin(s));
			q.yz = root + d;
			s = glance * 0.5 * one.y * (1.0 - feeds);
			e = vec2(q.x, q.z - two.y);
			e = TURN(e, cos(s), sin(s));
			n.xz = TURN(n.xz, cos(s), sin(s));
			q.xz = vec2(0.0, two.y) + e;
		} else if (part > 1.5 && part < 2.5) {
			// A tail hangs, swishes, and streams out behind at a run.
			float s = one.y, long_ = two.z, sway = two.w;
			float swish = sway * (0.10 * sin(t * 1.3 + own * 50.0 - s * 1.5) + 0.34 * smoothstep(0.55, 1.0, sin(t * 0.61 + own * 70.0)) * sin(t * 6.0 + own * 9.0 - s * 1.8));
			swish = swish * (1.0 - 0.6 * c) + 0.08 * goes * sway * sin(round_ * 2.0 - s * 2.0);
			float lift = (0.55 * c + 0.12 * b) * one.z;
			float k = swish * s, l = -lift * s;
			// Lying it goes out behind along the ground, as far round as `Body` found that it has to.
			l -= smoothstep(0.0, 0.2, s) * three.x * lies;
			vec3 d = q - vec3(0.0, two.xy);
			d.yz = TURN(d.yz, cos(l), sin(l));
			n.yz = TURN(n.yz, cos(l), sin(l));
			d.xy = d.xy + vec2(-d.y, 0.0) * k;
			d.xz = TURN(d.xz, cos(k), sin(k));
			n.xz = TURN(n.xz, cos(k), sin(k));
			q = vec3(0.0, two.xy) + d;
		} else if (part > 2.5 && part < 3.5) {
			// A wing: about the shoulder, the elbow and the wrist. On the ground it lies on the flank, where `Body` put it.
			float s = one.y, side = two.x < 0.0 ? -1.0 : 1.0;
			vec3 root = two.xyz, d = vec3(q.x * side, q.yz);
			vec2 shoulder = vec2(root.x * side, root.z);
			float elbow = three.x * side, wrist = three.y * side, up = sin(round_), late = sin(round_ - 0.9), strong = 1.0 - glides;
			// The outer joints first. A wing that goes up is drawn in a little.
			float draw_ = strong * max(cos(round_), 0.0);
			float w = smoothstep(1.75, 2.25, s) * (0.45 * draw_ + 0.18 * glides);
			vec2 joint = vec2(wrist, root.z), e = TURN(d.xz - joint, cos(w), sin(w)) + joint;
			w = smoothstep(0.75, 1.25, s) * (-0.35 * draw_ - 0.12 * glides);
			joint.x = elbow;
			e = TURN(e - joint, cos(w), sin(w)) + joint;
			w = smoothstep(-0.2, 0.3, s) * 0.1 * draw_;
			d.xz = TURN(e - shoulder, cos(w), sin(w)) + shoulder;
			float tip = strong * 0.42 * late * smoothstep(0.8, 2.4, s);
			w = strong * (0.62 * up + 0.12) + glides * 0.12;
			vec2 f = vec2(d.x - shoulder.x, d.y - root.y);
			f = TURN(f, cos(w), sin(w));
			vec3 m = vec3(n.x * side, n.yz);
			m.xy = TURN(m.xy, cos(w), sin(w));
			// The outer half lags behind the inner.
			f.y += tip * max(length(f) - (elbow - shoulder.x), 0.0);
			d.xy = f + vec2(shoulder.x, root.y);
			vec3 shut = vec3(cos(three.w), sin(three.w), 0.0) * (n.y < 0.0 ? -1.0 : 1.0);
			q = mix(vec3(two.w, one.z, three.z), vec3(d.x * side, d.yz), flies);
			n = normalize(mix(vec3(shut.x * side, shut.yz), vec3(m.x * side, m.yz), flies) + 1e-4);
		} else if (part > 0.5 && part < 1.5) {
			// A leg. Where the foot is comes first.
			float s = one.y, k = one.z;
			vec2 hip = two.xy, knee = two.zw, ankle = three.xy, toe = vec2(0.0, three.z);
			bool front = k < 1.5, right = k > 0.5 && k < 1.5 || k > 2.5;
			float walk = bird ? (right ? 0.5 : 0.0) : front ? (right ? 0.75 : 0.25) : (right ? 0.5 : 0.0);
			float trot = bird ? walk : front ? (right ? 1.0 : 0.5) : (right ? 0.5 : 0.0);
			float run = bird ? walk : front ? (right ? 0.64 : 0.5) : (right ? 0.14 : 0.0);
			float p = fract(turn + mix(mix(walk, trot, b), run, c));
			if (hops > 0.0) p = fract(turn + (front ? 0.12 : 0.0));
			// The share of a turn that the foot is down, and never further from the hip than a leg can reach.
			float down = min(mix(mix(0.64, 0.46, b), 0.3, c), 1.05 * hip.x / metres);
			if (hops > 0.0) down = min(down, front ? 0.34 : 0.42);
			float air = clamp((p - down) / (1.0 - down), 0.0, 1.0);
			float along = p < down ? metres * (p - 0.5 * down) : metres * down * (0.5 - air * air * (3.0 - 2.0 * air));
			float high = p < down ? 0.0 : sin(3.14159 * pow(air, 0.8)) * stride.w * (1.0 + 0.8 * b + 1.6 * c);
			float heel = p < down ? 0.55 * smoothstep(0.55, 1.0, p / down) : mix(0.55, -0.15, smoothstep(0.35, 1.0, air)) + 0.7 * sin(3.14159 * air) * (0.6 + 0.6 * c);
			float steps = goes * (1.0 - flies);
			along *= steps; high *= steps; heel *= steps;
			float sprawl = three.w;
			// The trunk carries the hip with it.
			vec2 from = pin + TURN(hip - pin, bows.x, bows.y) + vec2(sink + heave - pitch * hip.y, 0.0);
			from.x = max(from.x, 0.12 * hip.x);
			if (hops > 0.0) high = high / (1.0 + 0.8 * b + 1.6 * c) + max(heave - 0.6 * stride.w, 0.0);
			vec2 foot = vec2(high, toe.y + along * (1.0 - sprawl));
			// Lying: the feet are drawn in under it.
			foot.y = mix(foot.y, mix(hip.y, toe.y, 0.4) - (front ? 0.12 : 0.05) * hip.x, lies);
			vec2 lower = ankle - toe;
			lower = TURN(lower, cos(-heel), sin(-heel));
			vec2 to = foot + lower;
			if (trails > 0.0) {
				// In the air the legs trail behind.
				to = mix(to, hip + vec2(-0.12, 0.93) * hip.x, trails);
				heel = mix(heel, 2.7, trails);
			}
			// Two bones that reach there, with the joint on the side where it is at rest.
			float upper0 = length(knee - hip), lower0 = length(ankle - knee);
			vec2 way = to - from;
			float far = max(length(way), 1e-4), most = (upper0 + lower0) * 0.999, grow = max(far / most, 1.0);
			float l1 = upper0 * grow, l2 = lower0 * grow;
			far = clamp(far, abs(l1 - l2) + 1e-4, l1 + l2);
			vec2 straight = ankle - hip, bent = knee - hip;
			float sideways = straight.x * bent.y - straight.y * bent.x < 0.0 ? -1.0 : 1.0;
			float angle = acos(clamp((l1 * l1 + far * far - l2 * l2) / (2.0 * l1 * far), -1.0, 1.0)) * sideways;
			way = normalize(way);
			vec2 joint = from + TURN(way, cos(angle), sin(angle)) * l1;
			// Folded under a lying trunk it would go into the ground.
			joint.x = mix(joint.x, max(joint.x, 0.16 * hip.x), lies);
			// Turns of the three pieces against how they were built.
			vec2 r1 = BACK(normalize(knee - hip), normalize(joint - from)), r2 = BACK(normalize(ankle - knee), normalize(to - joint)), r3 = vec2(cos(-heel), sin(-heel));
			vec2 p1 = from + TIMES(r1, q.yz - hip) * grow, p2 = joint + TIMES(r2, q.yz - knee) * grow, p3 = to + TIMES(r3, q.yz - ankle);
			float w1 = smoothstep(0.8, 1.2, s), w2 = smoothstep(1.85, 2.15, s);
			// The haunch stays with the trunk.
			float w0 = 1.0 - smoothstep(-0.05, 0.35, s);
			vec2 still = q.yz + from - hip;
			q.yz = mix(mix(mix(p1, still, w0 * 0.6), p2, w1), p3, w2);
			vec2 r = normalize(mix(mix(mix(r1, vec2(1.0, 0.0), w0 * 0.6), r2, w1), r3, w2));
			n.yz = TIMES(r, n.yz);
			if (sprawl > 0.0) {
				// A leg that stands out swings round its hip.
				float side = q.x < 0.0 ? -1.0 : 1.0, share = smoothstep(0.0, 3.0, s);
				q.z += along * sprawl * share;
			}
		}
		if (part < 0.5 || part > 1.5) {
			// All but the legs goes with the trunk.
			q.yz = pin + TURN(q.yz - pin, bows.x, bows.y);
			n.yz = TURN(n.yz, bows.x, bows.y);
			q.y += sink + heave - pitch * q.z;
		}
		if (rolls > 0.0) {
			// A waddle: it leans over the foot that is down, and that foot stays where it is.
			float s = rolls * goes * (1.0 - flies) * cos(round_ - 2.0) * (part > 0.5 && part < 1.5 ? clamp(1.0 - 0.5 * one.y, 0.0, 1.0) : 1.0);
			q.xy = TURN(q.xy, cos(s), sin(s));
			n.xy = TURN(n.xy, cos(s), sin(s));
		}
		if (rig < 0.5 && one.y < 1.0 && part < 0.5 && three.w == 0.0) q.x += 0.006 * metres * goes * sin(round_) * (1.0 - one.y);
	} else if (rig < 4.5) {
		// Snakes, fish and whales: a wave that runs down the body.
		float strong, wave, phase;
		if (rig < 2.5) {
			// It lies in bends that stand still on the ground while the body goes through them.
			phase = 6.2831853 * (rest.z / stride.x - turn);
			strong = 0.16 * stride.x * (0.55 + 0.45 * goes);
			wave = 6.2831853 / stride.x;
		} else {
			float back = clamp(0.5 + rest.z / max(stride.x * 1.4, 1e-3), 0.0, 1.0);
			wave = 4.4 / max(stride.x * 1.4, 1e-3);
			phase = 6.2831853 * turn - rest.z * wave + 0.6 * own;
			wave = -wave;
			strong = stride.w * (0.1 + 0.9 * back * back) * (0.35 + 0.65 * a + 0.4 * b);
			// Hanging still it beats slowly.
			phase += (1.0 - a) * t * 2.0;
		}
		float swing = strong * sin(phase), slope = clamp(strong * wave * cos(phase), -1.2, 1.2), k = inversesqrt(1.0 + slope * slope);
		if (rig > 3.5) {
			q = vec3(rest.x, rest.y * k + swing, rest.z - rest.y * slope * k);
			n = normalize(vec3(n.x, n.y, n.z - n.y * slope));
		} else {
			q = vec3(rest.x * k + swing, rest.y, rest.z - rest.x * slope * k);
			n = normalize(vec3(n.x, n.y, n.z - n.x * slope));
		}
		// Fins at the sides fold with the beat.
		if (part > 2.5 && part < 3.5) q.y += 0.25 * abs(rest.x - two.x) * sin(6.2831853 * turn * 0.5 + t * 0.8 + own * 9.0);
	} else {
		// Each of a swarm on its own way about its home.
		float k = one.y * 61.0, fast = 0.7 + 0.6 * fract(k * 7.3);
		vec3 off = vec3(sin(t * fast + k) + 0.5 * sin(t * 2.3 * fast + k * 3.1), 0.6 * sin(t * 1.3 * fast + k * 1.7) + 0.4 * sin(t * 3.1 * fast + k), cos(t * 0.9 * fast + k * 2.3) + 0.5 * cos(t * 1.9 * fast + k * 0.7));
		vec3 then = vec3(cos(t * fast + k), 0.0, -sin(t * 0.9 * fast + k * 2.3));
		float yaw = atan(then.x, then.z);
		vec3 d = q - two.xyz;
		float beat = sin(t * 34.0 * fast + k);
		d.y += abs(one.z) * (0.75 * beat + 0.2);
		d.x *= 1.0 - 0.35 * abs(beat);
		d.xz = TURN(d.xz, cos(yaw), -sin(yaw));
		q = two.xyz + off * two.w + d;
	}
	// On a slope the body lies along it and the legs stay plumb.
	vec3 up = TurnToWorld(vec4(-v.Rotation.xyz, v.Rotation.w), sky.xyz);
	if (rig < 1.5) q += (up / max(up.y, 0.5) - vec3(0.0, 1.0, 0.0)) * max(rest.y, 0.0) * (1.0 - flies);
	v.Position += TurnToWorld(v.Rotation, (q - rest) * size);
	v.Normal = TurnToWorld(v.Rotation, normalize(n));
	v.Attribute[1] = vec4(rest, v.UV.x);
	v.Attribute[2] = vec4(normalize(v.RestNormal), own);
	v.Attribute[3] = vec4(part, one.y, 0.0, size);
}
]]

return Rig
