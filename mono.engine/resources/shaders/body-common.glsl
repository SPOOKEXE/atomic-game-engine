// What every body shader shares: the field's uniforms, the packed state and
// the quaternion arithmetic. `BodyField.cpp` fills `BodyUniforms`.
//
// Bodies live in the field's own frame, in metres and seconds. A "slot" is a
// body for as long as it lives; an "active index" is a body being simulated
// this step, and names its row in the work buffers.
#ifndef BODY_COMMON
#define BODY_COMMON

const uint BODY_NONE = 0xFFFFFFFFu;

// Bits of `body.Step.w`.
const uint BODY_SOLID_BOUNDS = 1u;
const uint BODY_CAN_SLEEP = 2u;
const uint BODY_FULL_STATE = 4u;
const uint BODY_SETTLING = 8u;
// Removes every body that starts the step.
const uint BODY_CLEAR = 16u;
const uint BODY_WAKE_ALL = 32u;
// The host has the events so far: start the list again.
const uint BODY_EVENTS_TAKEN = 64u;

layout(set = 2, binding = 0, std140) uniform BodyUniforms {
	// Slots, most active bodies, most manifolds, most pairs.
	uvec4 Limits;
	// The step's number, a pass's own number, the cell table's mask, flags.
	uvec4 Step;
	// Half the field's box, and the seconds of one step.
	vec4 Half;
	// In the field's frame, and friction.
	vec4 Gravity;
	// Restitution, linear and angular damping, the largest cell edge.
	vec4 Tuning;
	// Bits of the cell levels in use, slots being retired (first and count), and
	// the boxes `body-mark.comp` wakes bodies in.
	uvec4 Levels;
	// The field in the world.
	vec4 Origin;
	vec4 Turn;
	// Each pass's own values.
	vec4 Extra[8];
} body;

// Indices into the counter buffer. `body-begin.comp` clears the ones a step
// fills. What was lost and what left add up over the field's whole life.
const uint COUNT_ACTIVE = 0u;
const uint COUNT_ROUND_PAIRS = 1u;
const uint COUNT_HULL_PAIRS = 2u;
const uint COUNT_MANIFOLDS = 3u;
const uint COUNT_WORLD_PAIRS = 4u;
// The manifolds of the step before.
const uint COUNT_OLD_MANIFOLDS = 5u;
const uint COUNT_COLOURS = 8u;
const uint BODY_COLOURS = 12u;
const uint COLOUR_STARTS = 24u;
// Totals for `GpuBodyReport`, in its order.
const uint TOTAL_ALIVE = 48u;
const uint TOTAL_AWAKE = 49u;
const uint TOTAL_PAIRS = 50u;
const uint TOTAL_MANIFOLDS = 51u;
const uint TOTAL_LOST_PAIRS = 52u;
const uint TOTAL_LOST_MANIFOLDS = 53u;
const uint TOTAL_LEFT = 54u;
const uint TOTAL_UNCOLOURED = 55u;
const uint TOTAL_WAITING = 56u;
const uint TOTAL_LOST_CELLS = 57u;
const uint TOTAL_WORLD_LOST = 58u;
const uint TOTAL_WORLD_PAIRS = 59u;
// Events since the host last took them, and ever turned away.
const uint TOTAL_EVENTS = 60u;
const uint TOTAL_LOST_EVENTS = 61u;
// The box round every body, as 16 bits an axis of the field's.
const uint BOUNDS_LOW = 64u;
const uint BOUNDS_HIGH = 67u;
const uint BODY_COUNTERS = 80u;

// --- quaternions, xyzw ------------------------------------------------------

vec3 Rotate(vec4 q, vec3 v) {
	vec3 twice = 2.0 * cross(q.xyz, v);
	return v + q.w * twice + cross(q.xyz, twice);
}

vec3 RotateBack(vec4 q, vec3 v) {
	return Rotate(vec4(-q.xyz, q.w), v);
}

vec4 Multiply(vec4 a, vec4 b) {
	return vec4(a.w * b.xyz + b.w * a.xyz + cross(a.xyz, b.xyz), a.w * b.w - dot(a.xyz, b.xyz));
}

vec4 Conjugate(vec4 q) {
	return vec4(-q.xyz, q.w);
}

// Turns by a rotation vector, exactly.
vec4 Integrate(vec4 q, vec3 turn) {
	float angle = length(turn);
	float s = angle > 1e-5 ? sin(0.5 * angle) / angle : 0.5;
	return normalize(Multiply(vec4(turn * s, cos(0.5 * angle)), q));
}

// --- hashing ----------------------------------------------------------------

uint Scramble(uint x) {
	x ^= x >> 16u;
	x *= 0x7FEB352Du;
	x ^= x >> 15u;
	x *= 0x846CA68Bu;
	return x ^ x >> 16u;
}

float Unit(uint x) {
	return float(Scramble(x) >> 8u) * (1.0 / 16777216.0);
}

// --- state ------------------------------------------------------------------

struct BodyState {
	vec3 Position;
	vec4 Rotation;
	vec3 Linear;
	vec3 Angular;
	uint Shape;
	float Scale;
	// Steps spent still, or `TIMER_WOKEN` in the step after it woke.
	uint Timer;
	// The step it is removed at, or zero.
	uint Expiry;
	bool Alive;
	bool Asleep;
};

const uint TIMER_WOKEN = 63u;
const uint TIMER_MOST = 60u;
// Steps of stillness before a body may sleep.
const uint TIMER_SLEEP = 30u;

uint StateStride() {
	return (body.Step.w & BODY_FULL_STATE) != 0u ? 16u : 8u;
}

// The largest component is left out and its sign folded in, so three numbers
// of 15 bits cover plus or minus a root of a half.
void PackRotation(vec4 q, out uint first, out uint second) {
	vec4 size = abs(q);
	uint largest = 0u;
	for (uint axis = 1u; axis < 4u; axis++)
		if (size[axis] > size[largest]) largest = axis;
	if (q[largest] < 0.0) q = -q;
	uvec3 words;
	uint at = 0u;
	for (uint axis = 0u; axis < 4u; axis++) {
		if (axis == largest) continue;
		words[at++] = uint(clamp(round((q[axis] * 1.41421356 * 0.5 + 0.5) * 32766.0), 0.0, 32766.0));
	}
	first = words.x | words.y << 15u | largest << 30u;
	second = words.z;
}

vec4 UnpackRotation(uint first, uint second) {
	vec3 small = vec3(first & 0x7FFFu, first >> 15u & 0x7FFFu, second & 0x7FFFu);
	small = (small / 32766.0 * 2.0 - 1.0) * 0.70710678;
	uint largest = first >> 30u;
	vec4 q;
	uint at = 0u;
	for (uint axis = 0u; axis < 4u; axis++)
		q[axis] = axis == largest ? sqrt(max(1.0 - dot(small, small), 0.0)) : small[at++];
	return normalize(q);
}

// Bits 15 to 31 of the second rotation word, in both forms of the state.
uint PackTraits(BodyState s) {
	uint scale = uint(clamp(round(s.Scale * 128.0) - 1.0, 0.0, 127.0));
	return s.Shape << 15u | (s.Asleep ? 1u << 18u : 0u) | min(s.Timer, 63u) << 19u | scale << 25u;
}

void UnpackTraits(uint word, inout BodyState s) {
	s.Shape = word >> 15u & 7u;
	s.Asleep = (word & 1u << 18u) != 0u;
	s.Timer = word >> 19u & 63u;
	s.Scale = (float(word >> 25u) + 1.0) / 128.0;
}

const float POSITION_STEPS = 2097151.0;

// --- tangents ---------------------------------------------------------------

void TangentsOf(vec3 n, out vec3 s, out vec3 t) {
	float side = n.z >= 0.0 ? 1.0 : -1.0;
	float a = -1.0 / (side + n.z);
	float b = n.x * n.y * a;
	s = vec3(1.0 + side * n.x * n.x * a, side * b, -side * n.x);
	t = vec3(b, side + n.y * n.y * a, -n.y);
}

#endif
