--!strict
-- The light of a black hole as a lens program: every ray that meets the lens is marched along the
-- way it really bends, and gathers the glow of the gas it goes through. So the far side of the disk
-- stands over the hole and under it, and a thin ring of light that went round is at its edge.
--
-- `HoleLight.Install()` puts the program in the world and returns its name for `ShaderLens.Shader`.
--
-- What it reads of the lens: `HorizonRadius` is the hole, whose shadow looks 2.6 times as large.
-- `WarpRadius` is where rays begin to bend and must hold the disk, which ends at DISK_OUT holes.
-- The lens's own Y is the axis of the disk. `Strength` is how bright the gas is, and `Spin`, 0 to
-- 1, how much brighter the side is that comes towards the eye.
local Lighting = game:GetService("Lighting")

local HoleLight = {}

local NAME = "hole-light"

local SOURCE = [[
#version 450

// What every lens program is given: the picture so far, how far off each pixel of it is in metres,
// and the lenses. A program writes one colour.
layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;
layout(set = 2, binding = 0) uniform sampler2D sceneColour;
layout(set = 2, binding = 1) uniform sampler2D linearDepth;

struct Lens {
	vec4 CentreRadius;
	vec4 AxisXInner;
	vec4 AxisYFalloff;
	vec4 AxisZStrength;
	vec4 SpinPriority;
};

layout(set = 3, binding = 0) uniform LensPass {
	mat4 ViewProjection;
	mat4 InverseViewProjection;
	vec4 Target;
	vec4 Eye;
	vec4 TimeCount;
	Lens Lenses[16];
	vec4 CameraDepth;
} pass;

// The way from the eye through a pixel. The matrix's third column holds the eye and the first two
// what a step across the picture is, so it does not matter which way depth is stored.
vec3 WayThrough(vec2 uv) {
	mat4 back = pass.InverseViewProjection, rows = transpose(pass.ViewProjection);
	vec3 eye = pass.Eye.xyz;
	vec3 right = back[0].xyz - back[0].w * eye, up = back[1].xyz - back[1].w * eye;
	vec2 middle = vec2(dot(rows[0].xyz, rows[3].xyz), dot(rows[1].xyz, rows[3].xyz)) / dot(rows[3].xyz, rows[3].xyz);
	vec2 off = vec2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0) - middle;
	return normalize(pass.CameraDepth.xyz / length(pass.CameraDepth.xyz) + right * off.x + up * off.y);
}

// How far along a ray a ball begins, or less than nought where it is not met. Nought from within.
float Enters(vec3 from, vec3 way, float radius) {
	float along = dot(from, way);
	float under = along * along - dot(from, from) + radius * radius;
	if (under < 0.0 || sqrt(under) < along) return -1.0;
	return max(-along - sqrt(under), 0.0);
}

// All lengths are in radii of the hole.
const float DISK_IN = 2.7;
const float DISK_OUT = 13.0;
const int STEPS = 260;
// Metres after which what the picture shows is only the sky.
const float SKY = 800.0;

uint Mix(uint value) {
	value ^= value >> 16u;
	value *= 0x7FEB352Du;
	value ^= value >> 15u;
	value *= 0x846CA68Bu;
	return value ^ (value >> 16u);
}

float Hash(ivec3 cell) {
	return float(Mix(uint(cell.x) + Mix(uint(cell.y) + Mix(uint(cell.z)))) >> 8u) / 16777216.0;
}

// Smooth noise from 0 to 1 that repeats after `period` cells along X.
float Noise(vec3 at, int period) {
	ivec3 cell = ivec3(floor(at));
	vec3 share = at - vec3(cell);
	share = share * share * (3.0 - 2.0 * share);
	int left = (cell.x % period + period) % period;
	int right = (left + 1) % period;
	vec4 low = vec4(
		Hash(ivec3(left, cell.yz)), Hash(ivec3(right, cell.yz)),
		Hash(ivec3(left, cell.y + 1, cell.z)), Hash(ivec3(right, cell.y + 1, cell.z)));
	vec4 high = vec4(
		Hash(ivec3(left, cell.y, cell.z + 1)), Hash(ivec3(right, cell.y, cell.z + 1)),
		Hash(ivec3(left, cell.yz + 1)), Hash(ivec3(right, cell.yz + 1)));
	vec4 deep = mix(low, high, share.z);
	vec2 across = mix(deep.xy, deep.zw, share.y);
	return mix(across.x, across.y, share.x);
}

// How much gas is at a place, 0 to 1, drawn out along its way round. `size` is what one pixel
// covers there: what is finer than that is left out.
float Streaks(float radius, float turn, float height, float size) {
	const float ROUND = 6.2831853;
	float whole = turn / ROUND;
	float sum = 0.0, weight = 0.0, strength = 0.5;
	// Cells round the disk, per radius outwards, and per radius upwards.
	vec3 often = vec3(16.0, 2.6, 3.0);
	for (int octave = 0; octave < 6; ++octave) {
		float seen = 1.0 - smoothstep(0.35, 0.9, size * often.y);
		if (seen <= 0.0) break;
		vec3 at = vec3(whole * often.x, radius * often.y + float(octave) * 17.3, height * often.z + float(octave) * 5.1);
		sum += strength * seen * Noise(at, int(often.x));
		weight += strength * seen;
		strength *= 0.80;
		often = vec3(floor(often.x * 2.4), often.yz * vec2(2.3, 2.0));
	}
	return weight > 0.0 ? sum / weight : 0.5;
}

float Thickness(float radius) {
	return 0.05 + 0.028 * radius;
}

// The glow and the thickness of the gas at a place.
void Gas(vec3 at, vec3 way, float size, float time, float beaming, out vec3 glow, out float dense) {
	glow = vec3(0.0);
	dense = 0.0;
	float radius = length(at.xz);
	float tall = at.y / Thickness(radius);
	if (radius < DISK_IN - 0.3 || radius > DISK_OUT || abs(tall) > 2.6) return;
	float edge = smoothstep(DISK_IN - 0.3, DISK_IN + 0.5, radius) * (1.0 - smoothstep(DISK_OUT * 0.55, DISK_OUT, radius));
	float layer = exp(-tall * tall * 0.9);

	// The inside goes round faster, which would wind the streaks up without end. So two ages of the
	// same gas take turns, each unwound before it is seen again.
	float pace = 1.5 * pow(radius, -1.5);
	float turn = atan(at.z, at.x);
	const float AGE = 26.0;
	float first = fract(time / AGE), second = fract(time / AGE + 0.5);
	float share = abs(first * 2.0 - 1.0);
	float streaks = 0.0;
	if (share < 0.999) streaks += (1.0 - share) * Streaks(radius, turn - pace * (first - 0.5) * AGE, at.y, size);
	if (share > 0.001) streaks += share * Streaks(radius + 31.7, turn - pace * (second - 0.5) * AGE, at.y, size);
	// Two noises on top of one another are flatter than one.
	streaks = 0.5 + (streaks - 0.5) / sqrt(share * share + (1.0 - share) * (1.0 - share));

	// The gas is smooth where it is hot, and torn into threads further out.
	float torn = smoothstep(3.0, 9.0, radius);
	float threads = smoothstep(0.36 + 0.07 * torn, 0.60 + 0.04 * torn, streaks);
	dense = edge * layer * mix(0.3 + 0.7 * threads, 0.12 + 0.88 * threads, torn);

	float heat = pow(DISK_IN / radius, 0.9) * (0.55 + 0.9 * streaks);
	vec3 dust = vec3(0.30, 0.055, 0.012), ember = vec3(1.0, 0.30, 0.055), pale = vec3(1.0, 0.70, 0.46), white = vec3(1.0, 0.94, 0.98);
	vec3 colour = mix(dust, ember, smoothstep(0.14, 0.34, heat));
	colour = mix(colour, pale, smoothstep(0.32, 0.66, heat));
	colour = mix(colour, white, smoothstep(0.62, 1.0, heat));

	// Gas that comes towards the eye is brighter.
	vec3 went = normalize(vec3(-at.z, 0.0, at.x));
	float speed = 0.55 * sqrt(1.0 / max(radius, 1.5));
	float beam = pow(1.0 / (1.0 + speed * dot(went, way)), 3.0 * beaming);
	glow = colour * (0.05 + 1.1 * heat * heat + 5.0 * heat * heat * heat * heat) * beam * (0.08 + 1.4 * threads * threads);
}

vec2 UvFor(vec3 world, out bool ahead) {
	vec4 clip = pass.ViewProjection * vec4(world, 1.0);
	ahead = clip.w > 1e-6;
	vec2 ndc = clip.xy / max(clip.w, 1e-6);
	return vec2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
}

// Few and faint stars. They are here and not in the sky, as a bent ray often leaves for a part of
// the sky that the picture does not have.
vec3 Stars(vec3 way) {
	vec3 at = way * 110.0;
	ivec3 cell = ivec3(floor(at));
	float chance = Hash(cell);
	if (chance < 0.994) return vec3(0.0);
	vec3 off = at - vec3(cell) - 0.5;
	return mix(vec3(1.0, 0.8, 0.62), vec3(0.7, 0.84, 1.0), fract(chance * 5077.0)) * (chance - 0.994) * 150.0 * exp(-dot(off, off) * 70.0);
}

void main() {
	vec3 scene = textureLod(sceneColour, inUv, 0.0).rgb;
	vec3 eye = pass.Eye.xyz, ray = WayThrough(inUv);
	float depth = textureLod(linearDepth, inUv, 0.0).r;
	outColour = vec4(depth < SKY ? scene : scene + Stars(ray), 1.0);
	Lens lens = pass.Lenses[0];
	float metres = lens.AxisXInner.w;
	float reach = lens.CentreRadius.w;
	float forward = dot(pass.CameraDepth.xyz, ray);
	float enter = Enters(eye - lens.CentreRadius.xyz, ray, reach);
	if (!(metres > 1e-4) || !(forward > 1e-6) || enter < 0.0) return;
	float eyeDepth = dot(pass.CameraDepth, vec4(eye, 1.0));
	// Metres along the straight ray to what the scene has there.
	float solid = (depth - eyeDepth) / forward;
	if (solid <= enter) return;

	mat3 axes = mat3(lens.AxisXInner.xyz, lens.AxisYFalloff.xyz, lens.AxisZStrength.xyz);
	vec3 at = (eye + ray * enter - lens.CentreRadius.xyz) * axes / metres;
	vec3 way = ray * axes;
	float edge = reach / metres;
	float time = pass.TimeCount.x;
	float bright = lens.AxisZStrength.w;
	float beaming = clamp(lens.SpinPriority.x, 0.0, 1.0);
	// What one pixel covers for each radius of way.
	float spread = max(length(dFdx(ray)), length(dFdy(ray)));

	// The bend of light round a hole that does not turn: this pull keeps a ray on its geodesic.
	vec3 moment = cross(at, way);
	float pull = -1.5 * dot(moment, moment);

	// Each pixel begins a little further on, so the steps do not show as shells.
	float jitter = 0.3 + 0.7 * Hash(ivec3(gl_FragCoord.xy, int(time * 24.0)));

	vec3 light = vec3(0.0), haze = vec3(0.0);
	float clear = 1.0, gone = enter / metres;
	bool fell = false, met = false;
	for (int index = 0; index < STEPS; ++index) {
		float radius = length(at);
		if (radius < 1.02) {
			fell = true;
			break;
		}
		if (radius > edge * 1.001 && dot(at, way) > 0.0) break;
		// Long steps in the open, short ones at the hole and in the gas.
		float pace = 0.10 * radius * smoothstep(0.7, 3.2, radius) + 0.012;
		float across = length(at.xz);
		float thick = Thickness(across);
		if (across < DISK_OUT + 1.0 && across > DISK_IN - 1.2) {
			float off = abs(at.y) - 2.4 * thick;
			float gas = clamp(0.26 * thick / max(abs(way.y), 0.25), 0.015, 0.16);
			pace = min(pace, off > 0.0 ? max(off / max(abs(way.y), 0.05) * 0.8, gas) : gas);
		}
		float moved = index == 0 ? pace * jitter : pace;

		vec3 bend = pull * at / pow(radius, 5.0);
		vec3 half_ = way + bend * moved * 0.5;
		vec3 next = at + half_ * moved;
		float after = length(next);
		way = half_ + pull * next / pow(after, 5.0) * moved * 0.5;
		at = next;
		gone += moved;

		if (gone * metres > solid) {
			met = true;
			break;
		}
		vec3 glow;
		float dense;
		Gas(at, way, gone * spread, time, beaming, glow, dense);
		if (dense > 0.0) {
			float stop = 1.0 - exp(-dense * moved * 7.0);
			light += clear * stop * glow;
			clear *= 1.0 - stop;
			if (clear < 0.01) break;
		}
		// The air of light round it all, which is before the shadow as well.
		haze += clear * moved * vec3(0.80, 0.64, 0.60) * 0.007 / (0.6 + after * after * 0.35);
	}

	vec3 behind = vec3(0.0);
	if (met) {
		behind = scene;
	} else if (!fell && clear >= 0.01) {
		vec3 heading = normalize(axes * way);
		vec3 leaves = lens.CentreRadius.xyz + axes * at * metres;
		bool ahead;
		vec2 uv = UvFor(leaves + heading * 1.0e4, ahead);
		float deep = textureLod(linearDepth, uv, 0.0).r;
		// Again for something that is near enough to stand elsewhere.
		float far = (deep - dot(pass.CameraDepth, vec4(leaves, 1.0))) / max(dot(pass.CameraDepth.xyz, heading), 1e-3);
		if (ahead && far > 0.0 && deep < SKY) {
			uv = UvFor(leaves + heading * far, ahead);
			deep = textureLod(linearDepth, uv, 0.0).r;
		}
		vec2 rim = min(uv, 1.0 - uv);
		float held = ahead ? smoothstep(0.0, 0.03, min(rim.x, rim.y)) : 0.0;
		// What stands before the hole is not behind it, nor is the edge it has in the picture.
		float nearest = deep;
		for (int side = 0; side < 4; ++side) {
			vec2 off = (side < 2 ? vec2(0.004, 0.0) : vec2(0.0, 0.007)) * (side % 2 == 0 ? 1.0 : -1.0);
			nearest = min(nearest, textureLod(linearDepth, uv + off, 0.0).r);
		}
		if (nearest < dot(pass.CameraDepth, vec4(lens.CentreRadius.xyz, 1.0))) held = 0.0;
		// The sky where this pixel looks stands in for what the picture does not have.
		behind = mix(depth < SKY ? vec3(0.0) : scene, textureLod(sceneColour, uv, 0.0).rgb, held);
		if (held < 1.0 || deep >= SKY) behind += Stars(heading);
	}
	outColour = vec4(behind * clear + (light + haze) * bright, 1.0);
}
]]

function HoleLight.Install(): string
	local shader = Instance.new("LensShader")
	shader.Name = NAME
	shader.Source = SOURCE
	shader.Parent = Lighting
	return NAME
end

return HoleLight
