// Writing contact events for the host. Bind `counters` and `events` first.

struct BodyEvent {
	// Step, a body's slot, its partner as a contact's key, and the kind with the
	// two shapes above it.
	uvec4 Info;
	// Where, from the field's centre, and the push in newton seconds.
	vec4 Point;
	// From the body to its partner.
	vec4 Normal;
};

// `gpu_body_event` in `GpuBodyField.hpp`.
const uint EVENT_ENTER = 1u;
const uint EVENT_STAY = 2u;
const uint EVENT_EXIT = 4u;
// `GPU_BODY_EVENTS` in `GpuBodies.hpp`.
const uint MOST_EVENTS = 4096u;

layout(set = 1, binding = 0, std430) buffer Counters { uint words[]; } counters;
layout(set = 1, binding = 1, std430) writeonly buffer Events { BodyEvent rows[]; } events;

void Report(uint kind, uint slot, uint key, uint shape, uint other, vec3 point, vec3 normal, float push) {
	uint at = atomicAdd(counters.words[TOTAL_EVENTS], 1u);
	if (at >= MOST_EVENTS) {
		atomicAdd(counters.words[TOTAL_LOST_EVENTS], 1u);
		return;
	}
	events.rows[at] = BodyEvent(
		uvec4(body.Step.x, slot, key, kind | shape << 8u | other << 16u), vec4(point, push), vec4(normal, 0.0)
	);
}

// What the pair asked for: the bits of both sides that hear the other, and the
// least push either wants.
uint Wanted(uint shape, uint other, bool world, out float least) {
	uvec4 mine = shapes.rows[shape].Report;
	if (world) {
		least = uintBitsToFloat(mine.w);
		return mine.z;
	}
	uvec4 theirs = shapes.rows[other].Report;
	bool hears = mine.z != 0u && (mine.y & theirs.x) != 0u, heard = theirs.z != 0u && (theirs.y & mine.x) != 0u;
	least = min(hears ? uintBitsToFloat(mine.w) : 1e30, heard ? uintBitsToFloat(theirs.w) : 1e30);
	return (hears ? mine.z : 0u) | (heard ? theirs.z : 0u);
}
