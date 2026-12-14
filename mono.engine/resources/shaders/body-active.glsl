// One body being simulated, at the pose the step starts from.

struct ActiveBody {
	// w the mass.
	vec4 Position;
	vec4 Rotation;
	// The velocity it would have with nothing touching it; w how far it may
	// reach this step past its surface.
	vec4 Target;
	// The same for its spin; w the radius of a ball that holds it.
	vec4 Spin;
	// Inertia about the field's axes: xx, yy, zz, and the scale in w; then xy,
	// xz, yz.
	vec4 Inertia;
	vec4 Products;
	// Slot, shape, timer, flags.
	uvec4 Info;
	// The velocity the step starts with.
	vec4 Linear;
	vec4 Angular;
};

// Removed at the end of this step, after it has woken what it touches.
const uint ACTIVE_DYING = 1u;
// It slept last step, so its contacts are not new.
const uint ACTIVE_WOKEN = 2u;
// The colour it had last, from this bit up.
const uint ACTIVE_COLOUR_SHIFT = 8u;

struct BodyMotion {
	vec4 Linear;
	vec4 Angular;
};

vec3 TimesInertia(ActiveBody b, vec3 v) {
	return vec3(
		b.Inertia.x * v.x + b.Products.x * v.y + b.Products.y * v.z,
		b.Products.x * v.x + b.Inertia.y * v.y + b.Products.z * v.z,
		b.Products.y * v.x + b.Products.z * v.y + b.Inertia.z * v.z
	);
}
