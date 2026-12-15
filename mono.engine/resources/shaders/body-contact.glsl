// What the narrow phase leaves for the solver.
//
// The normal runs from A to B. A is always simulated; B may be asleep or part of
// the world, and then nothing moves it. The impulse on B is along the normal.

const uint CONTACT_POINTS = 4u;
// Bits of `Info.w` above the point count.
const uint CONTACT_WORLD = 16u;
// What events go by: some point is near enough to still touch, some point does
// touch, and one of the two asked to hear of it.
const uint CONTACT_NEAR = 8u;
const uint CONTACT_MET = 64u;
const uint CONTACT_HEARD = 128u;
// The two have begun to touch and not parted. Set by `body-touch.comp`.
const uint CONTACT_TOUCHED = 32u;
// Set in the partner key of a contact with something that is not a body, and
// with it for one of the world's colliders, whose slot is below.
const uint WORLD_KEY = 0x80000000u;
const uint COLLIDER_KEY = 0x40000000u;
// Bits of `Info.w` from here up tell apart contacts with one partner: which
// triangle of a mesh, plus one.
const uint CONTACT_FEATURE_SHIFT = 8u;

struct BodyContact {
	// w the mass the pair has along any direction, lever arms aside.
	vec4 Normal;
	// A's active index, B's or `BODY_NONE`, B's slot or world key, count and
	// flags.
	uvec4 Info;
	// B's own speed along both tangents when the world moves it, the speed a
	// loaded point may give way at, and friction.
	vec4 Surface;
	// A's centre from B's, and the closing speed found before they met.
	vec4 Offset;
	// Each point from A's centre, and the speed at which its gap closes in one
	// step.
	vec4 Points[CONTACT_POINTS];
	// The speed that gets each point out of an overlap.
	vec4 Recover;
};

// Gaps, in metres, at which a touch begins and ends. The second is inside the
// margin every contact is kept within.
const float TOUCH_GAP = 0.001;
const float PART_GAP = 0.005;

struct BodyImpulse {
	vec4 Normal;
	vec4 First;
	vec4 Second;
	// Impulse per metre a second of error.
	vec4 Penalty;
};

// The impulse on B at one point for a relative velocity of B past A.
vec3 PointImpulse(BodyContact c, BodyImpulse i, uint at, vec3 along, bool settling) {
	float k = i.Penalty[at];
	float bias = c.Points[at].w - (settling ? c.Recover[at] : 0.0);
	float normal = max(i.Normal[at] - k * (along.x + bias), 0.0);
	vec2 slide = vec2(i.First[at], i.Second[at]) - k * (along.yz + c.Surface.xy);
	float most = c.Surface.w * normal, size = length(slide);
	if (size > most) slide *= most / max(size, 1e-12);
	return vec3(normal, slide);
}
