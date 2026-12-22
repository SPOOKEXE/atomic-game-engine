// What every narrow phase shares: the two solids of a pair, choosing four points
// out of many, and writing a contact with the impulses it had last step.
//
// Define `BODY_NARROW_WORLD` for the pass against the world, which finds each
// body's index of last step in its pair rather than in a table, and binds no
// state.
#define BODY_SHAPES_BINDING 0
#include "body-shapes.glsl"
#include "body-active.glsl"
#include "body-contact.glsl"
layout(set = 0, binding = 1, std430) readonly buffer Bodies { ActiveBody rows[]; } bodies;
#ifdef BODY_NARROW_WORLD
// The step before: whose contacts are whose, and those.
layout(set = 0, binding = 2, std430) readonly buffer OldAdjacency { uint words[]; } oldAdjacency;
layout(set = 0, binding = 3, std430) readonly buffer OldContacts { BodyContact rows[]; } oldContacts;
layout(set = 0, binding = 4, std430) readonly buffer OldImpulses { BodyImpulse rows[]; } oldImpulses;
// A's active index last step, which the pair brings.
uint oldIndexOfA = BODY_NONE;
#else
layout(set = 0, binding = 2, std430) readonly buffer States { uint words[]; } states;
// The step before: its active indices, whose contacts are whose, and those.
layout(set = 0, binding = 3, std430) readonly buffer OldActiveOf { uint words[]; } oldActiveOf;
layout(set = 0, binding = 4, std430) readonly buffer OldAdjacency { uint words[]; } oldAdjacency;
layout(set = 0, binding = 5, std430) readonly buffer OldContacts { BodyContact rows[]; } oldContacts;
layout(set = 0, binding = 6, std430) readonly buffer OldImpulses { BodyImpulse rows[]; } oldImpulses;
#define BODY_STATE_WORDS states.words
#include "body-state.glsl"
#endif
layout(set = 1, binding = 0, std430) buffer Contacts { BodyContact rows[]; } contacts;
layout(set = 1, binding = 1, std430) buffer Impulses { BodyImpulse rows[]; } impulses;
layout(set = 1, binding = 2, std430) buffer Counters { uint words[]; } counters;

// The layers of the part of the world touched.
uint layersOfWorld = 1u;

// Points closer than this to one of last step's take over its impulse.
const float SAME_POINT = 0.02;
const float SLOP = 0.0005;
const float NEAR = 0.01;

struct Solid {
	vec3 Position;
	vec4 Rotation;
	float Scale;
	float Mass;
	uint Shape;
	uint Slot;
	uint Index;
	vec3 Target;
	vec3 Linear;
	vec3 Angular;
	float Spin;
};

Solid SolidOfActive(uint index) {
	ActiveBody b = bodies.rows[index];
	return Solid(
		b.Position.xyz, b.Rotation, b.Inertia.w, b.Position.w, b.Info.y, b.Info.x, index, b.Target.xyz,
		b.Linear.xyz, b.Angular.xyz, length(b.Spin.xyz) * b.Spin.w
	);
}

#ifndef BODY_NARROW_WORLD
Solid SolidOf(uint partner) {
	if ((partner & 0x80000000u) == 0u) return SolidOfActive(partner);
	uint slot = partner & 0x7FFFFFFFu;
	BodyState s = LoadBody(slot);
	return Solid(
		s.Position, s.Rotation, s.Scale, 0.0, s.Shape, slot, BODY_NONE, vec3(0.0), vec3(0.0), vec3(0.0), 0.0
	);
}
#endif

// --- choosing points --------------------------------------------------------

// The four furthest out along the diagonals of `outward`, and the deepest.
vec3 outward[2];
vec4 furthest[4];
float reached[4];
vec4 deepest;

void OpenPoints(vec3 u, vec3 v) {
	outward[0] = u + v;
	outward[1] = u - v;
	for (uint at = 0u; at < 4u; at++)
		reached[at] = -1e30;
	deepest = vec4(0.0, 0.0, 0.0, 1e30);
}

// `point.w` is the gap there.
void OfferPoint(vec4 point) {
	if (point.w < deepest.w) deepest = point;
	for (uint at = 0u; at < 4u; at++) {
		float side = dot(outward[at >> 1u], point.xyz);
		float score = ((at & 1u) == 0u ? side : -side) - 0.01 * point.w;
		if (score > reached[at]) {
			reached[at] = score;
			furthest[at] = point;
		}
	}
}

uint ClosePoints(out vec4 points[4]) {
	uint count = 0u;
	if (deepest.w > 1e29) return 0u;
	for (uint at = 0u; at < 4u; at++) {
		bool fresh = true;
		for (uint other = 0u; other < count; other++)
			if (distance(points[other].xyz, furthest[at].xyz) < 1e-3) fresh = false;
		if (fresh) points[count++] = furthest[at];
	}
	float nearest = 1e30, least = 1e30;
	uint place = 0u;
	for (uint at = 0u; at < count; at++) {
		float apart = distance(points[at].xyz, deepest.xyz);
		least = min(least, points[at].w);
		if (apart < nearest) {
			nearest = apart;
			place = at;
		}
	}
	if (least > deepest.w + 1e-4) points[count < 4u ? count++ : place] = deepest;
	return count;
}

// --- writing a contact ------------------------------------------------------

// Last step's contact between the same two, or `BODY_NONE`. `turned` is set when
// A was B then. `feature` tells apart the triangles of one mesh.
uint FindOld(Solid a, uint key, uint feature, out bool turned) {
	turned = false;
#ifdef BODY_NARROW_WORLD
	uint mine = oldIndexOfA, theirs = BODY_NONE;
#else
	uint mine = oldActiveOf.words[a.Slot];
	uint theirs = (key & WORLD_KEY) != 0u ? BODY_NONE : oldActiveOf.words[key];
#endif
	uint from = mine != BODY_NONE ? mine : theirs;
	if (from == BODY_NONE) return BODY_NONE;
	uint end = oldAdjacency.words[from];
	for (uint at = from == 0u ? 0u : oldAdjacency.words[from - 1u]; at < end; at++) {
		uint row = oldAdjacency.words[body.Limits.y + 1u + at];
		uvec4 info = oldContacts.rows[row].Info;
		if (info.x == mine && info.z == key && info.w >> CONTACT_FEATURE_SHIFT == feature) return row;
		if (theirs != BODY_NONE && info.x == theirs && info.z == a.Slot) {
			turned = true;
			return row;
		}
	}
	return BODY_NONE;
}

// `points` are from A's centre with the gap in w. `surface` is how fast the
// world moves where it is touched.
void EmitContact(
	Solid a, Solid b, uint key, uint feature, vec3 normal, uint count, vec4 points[4], vec3 surface,
	float friction, float restitution
) {
	if (count == 0u) return;
	uint at = atomicAdd(counters.words[COUNT_MANIFOLDS], 1u);
	if (at >= body.Limits.z) {
		atomicAdd(counters.words[TOTAL_LOST_MANIFOLDS], 1u);
		return;
	}
	float dt = body.Half.w;
	bool world = (key & WORLD_KEY) != 0u;
	vec3 offset = world ? vec3(0.0) : a.Position - b.Position;
	vec3 first, second;
	TangentsOf(normal, first, second);
	BodyContact c;
	BodyImpulse i;
	i.Normal = i.First = i.Second = i.Penalty = vec4(0.0);
	c.Recover = vec4(0.0);

	bool turned;
	uint old = FindOld(a, key, feature, turned);
	uvec4 report = shapes.rows[a.Shape].Report;
	bool heard = report.z != 0u && (report.y & (world ? layersOfWorld : shapes.rows[b.Shape].Report.x)) != 0u;
	if (!world)
		heard = heard || shapes.rows[b.Shape].Report.z != 0u && (shapes.rows[b.Shape].Report.y & report.x) != 0u;
	uint before = 0u;
	float remembered = 0.0;
	vec3 oldFirst = vec3(0.0), oldSecond = vec3(0.0), shift = vec3(0.0);
	if (old != BODY_NONE) {
		before = oldContacts.rows[old].Info.w & 7u;
		remembered = oldContacts.rows[old].Offset.w;
		vec3 oldNormal = oldContacts.rows[old].Normal.xyz;
		TangentsOf(oldNormal, oldFirst, oldSecond);
		if (turned) {
			shift = oldContacts.rows[old].Offset.xyz;
			oldFirst = -oldFirst;
			oldSecond = -oldSecond;
		}
		if (dot(turned ? -oldNormal : oldNormal, normal) < 0.7) before = 0u;
	}

	float closing = 0.0, shallow = 1e30;
	for (uint p = 0u; p < CONTACT_POINTS; p++) {
		c.Points[p] = vec4(0.0);
		if (p >= count) continue;
		vec3 lever = points[p].xyz;
		float gap = points[p].w;
		vec3 past = (world ? surface : b.Linear + cross(b.Angular, lever + offset)) - a.Linear - cross(a.Angular, lever);
		closing = max(closing, -dot(past, normal));
		shallow = min(shallow, gap);
		float held = min(gap + SLOP, 0.0);
		c.Points[p] = vec4(lever, (gap + SLOP - held) / dt);
		c.Recover[p] = min(-held * 0.3 / dt, 3.0);
		float nearest = SAME_POINT;
		uint match = BODY_NONE;
		for (uint q = 0u; q < before; q++) {
			float apart = distance(oldContacts.rows[old].Points[q].xyz + shift, lever);
			if (apart < nearest) {
				nearest = apart;
				match = q;
			}
		}
		if (match != BODY_NONE) {
			vec3 slide = oldFirst * oldImpulses.rows[old].First[match] + oldSecond * oldImpulses.rows[old].Second[match];
			i.Normal[p] = oldImpulses.rows[old].Normal[match];
			i.First[p] = dot(slide, first);
			i.Second[p] = dot(slide, second);
		}
	}
	// A contact that stops a body short of a surface leaves nothing to bounce
	// with a step later, so the speed it came in at is handed on until they meet.
	float bounce = max(closing, remembered);
	bool met = shallow <= SLOP * 2.0;
	if (met && bounce > 1.0 && restitution > 0.0) {
		for (uint p = 0u; p < count; p++)
			if (points[p].w <= SLOP * 2.0) c.Points[p].w = min(c.Points[p].w, -restitution * bounce);
	}
	float give = max(0.2, 0.25 * closing);
	float mass = b.Index == BODY_NONE ? a.Mass : a.Mass * b.Mass / (a.Mass + b.Mass);
	for (uint p = 0u; p < count; p++)
		i.Penalty[p] = mass + length(vec3(i.Normal[p], i.First[p], i.Second[p])) / give;
	c.Normal = vec4(normal, mass);
	uint flags = (heard ? CONTACT_HEARD : 0u) | (shallow <= PART_GAP ? CONTACT_NEAR : 0u) |
				 (shallow <= TOUCH_GAP ? CONTACT_MET : 0u);
	c.Info = uvec4(a.Index, b.Index, key, count | flags | (world ? CONTACT_WORLD : 0u) | feature << CONTACT_FEATURE_SHIFT);
	c.Surface = vec4(dot(surface, first), dot(surface, second), give, friction);
	c.Offset = vec4(offset, met ? 0.0 : bounce);
	if (world)
		for (uint p = 0u; p < count; p++)
			c.Points[p].w += dot(surface, normal);
	contacts.rows[at] = c;
	impulses.rows[at] = i;
}

// How far apart two surfaces may be and still meet this step, whichever of the
// two is stopped on the way.
float MarginOf(Solid a, Solid b, vec3 normal) {
	float ours = dot(a.Target, normal), back = -dot(b.Target, normal);
	return NEAR + body.Half.w * (max(max(max(ours, back), ours + back), 0.0) + a.Spin + b.Spin);
}

void EmitPair(Solid a, Solid b, vec3 normal, uint count, vec4 points[4]) {
	float most = MarginOf(a, b, normal);
	uint kept = 0u;
	for (uint at = 0u; at < count; at++)
		if (points[at].w < most) points[kept++] = points[at];
	EmitContact(a, b, b.Slot, 0u, normal, kept, points, vec3(0.0), body.Gravity.w, body.Tuning.x);
}
