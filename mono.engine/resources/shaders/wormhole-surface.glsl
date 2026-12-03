// The wormhole surface and its geodesic march, ported from the CPU reference
// in `mono.engine/wormhole` (Shape.cpp, March.cpp) to float.
//
// Every function mirrors the C++ one of the same name. Lengths arrive already
// floored and clamped (`FillShapeUniforms`), so the shader never re-derives a
// constant the library owns. The root find and Newton settle stop at float
// rounding instead of the library's double tolerances; the parity test in
// `render/tests/WormholeGpu.cpp` measures what that costs.

const int SHAPE_SPHERE = 0;
const int SHAPE_DISC = 1;
const int SHAPE_BOX = 2;
const int SHAPE_PRISM = 3;
const int SHAPE_TORUS = 4;
const int SHAPE_CYLINDER = 5;

const float HALF_PI = 1.5707963267948966;
// Each end of the chord bracket may halve this many times (40 in doubles).
const int BRACKET_HALVINGS = 24;
const int ROOT_ITERATIONS = 16;
const int SETTLE_ITERATIONS = 16;
// A failed step is retried at half length this many times, as in the library.
const int STEP_HALVINGS = 8;
// Central-difference step for the normal, as a fraction of the feature
// length. The library uses 1e-5 in doubles; float cancellation needs more.
const float NORMAL_STEP = 2e-3;

struct WormholeSurface {
	int Kind;
	vec3 Size;
	float Depth;
	float Squash;
	float Softness;
	float Feature;
	float Bound;
	float LensRadius;
};

struct SurfaceState {
	vec4 Position;
	vec4 Direction;
	vec4 Normal;
};

float SmoothMinimum(float a, float b, float radius) {
	if (radius <= 0.0) {
		return min(a, b);
	}
	float weight = clamp(0.5 + 0.5 * (b - a) / radius, 0.0, 1.0);
	return b + (a - b) * weight - radius * weight * (1.0 - weight);
}

float TriangleDistance(float x, float y, float halfSide) {
	const float root3 = 1.7320508075688772;
	float px = abs(x) - halfSide;
	float py = y + halfSide / root3;
	if (px + root3 * py > 0.0) {
		float nx = (px - root3 * py) * 0.5;
		float ny = (-root3 * px - py) * 0.5;
		px = nx;
		py = ny;
	}
	px -= clamp(px, -2.0 * halfSide, 0.0);
	return -length(vec2(px, py)) * sign(py);
}

float Extrude(float planar, float along, float halfDepth) {
	float outside = abs(along) - halfDepth;
	return min(max(planar, outside), 0.0) + length(vec2(max(planar, 0.0), max(outside, 0.0)));
}

float ShapeDistance(WormholeSurface surface, vec3 point) {
	vec3 size = surface.Size;
	switch (surface.Kind) {
	case SHAPE_DISC:
		return length(vec2(max(length(point.xy) - size.x, 0.0), point.z)) - size.z;
	case SHAPE_BOX: {
		vec3 q = abs(point) - size;
		return length(max(q, vec3(0.0))) + min(max(q.x, max(q.y, q.z)), 0.0);
	}
	case SHAPE_PRISM:
		return Extrude(TriangleDistance(point.x, point.y, size.x), point.z, size.z);
	case SHAPE_TORUS:
		return length(vec2(length(point.xy) - size.x, point.z)) - size.y;
	case SHAPE_CYLINDER:
		return Extrude(length(point.xy) - size.x, point.z, size.z);
	default:
		return length(point) - size.x;
	}
}

float SquashScale(WormholeSurface surface, float w) {
	if (abs(w) >= surface.Depth) {
		return 1.0;
	}
	float along = w / surface.Depth;
	return 1.0 + (surface.Squash - 1.0) * (1.0 - along * along);
}

float ThroatDistance(WormholeSurface surface, vec4 point) {
	float scale = SquashScale(surface, point.w);
	return scale * ShapeDistance(surface, point.xyz / scale);
}

float SurfaceDistance(WormholeSurface surface, vec4 point) {
	float throat = Extrude(ThroatDistance(surface, point), point.w, surface.Depth);
	return SmoothMinimum(surface.Depth - abs(point.w), throat, surface.Softness);
}

vec4 SurfaceNormal(WormholeSurface surface, vec4 point) {
	float step = NORMAL_STEP * surface.Feature;
	vec4 gradient = vec4(
		SurfaceDistance(surface, point + vec4(step, 0, 0, 0)) - SurfaceDistance(surface, point - vec4(step, 0, 0, 0)),
		SurfaceDistance(surface, point + vec4(0, step, 0, 0)) - SurfaceDistance(surface, point - vec4(0, step, 0, 0)),
		SurfaceDistance(surface, point + vec4(0, 0, step, 0)) - SurfaceDistance(surface, point - vec4(0, 0, step, 0)),
		SurfaceDistance(surface, point + vec4(0, 0, 0, step)) - SurfaceDistance(surface, point - vec4(0, 0, 0, step))
	);
	float size = length(gradient);
	return size > 0.0 ? gradient / size : vec4(0.0);
}

bool OnFlatSheet(WormholeSurface surface, vec4 position) {
	return ThroatDistance(surface, position) > surface.Softness + 1e-6 * surface.Feature;
}

// Settles a 4D point onto the surface and projects its direction into the
// tangent space there.
bool Settle(WormholeSurface surface, vec4 position, vec4 direction, out SurfaceState state) {
	float tolerance = 1e-6 * surface.Feature;
	for (int iteration = 0; iteration < SETTLE_ITERATIONS; ++iteration) {
		float distance = SurfaceDistance(surface, position);
		if (abs(distance) <= tolerance) {
			break;
		}
		position -= SurfaceNormal(surface, position) * distance;
	}
	vec4 normal = SurfaceNormal(surface, position);
	vec4 tangent = direction - normal * dot(direction, normal);
	state.Position = position;
	state.Normal = normal;
	float size = length(tangent);
	state.Direction = size > 1e-6 ? tangent / size : vec4(0.0);
	return size > 1e-6;
}

float StepLength(WormholeSurface surface, SurfaceState state, float minimum, float maximum, float scale) {
	float toShape = ThroatDistance(surface, state.Position);
	if (toShape > surface.Softness) {
		return clamp(toShape - surface.Softness + minimum, minimum, maximum);
	}
	float toRim = max(surface.Depth - abs(state.Position.w), 0.0);
	float feature = max(max(toShape, 0.0) + min(toRim, surface.Feature), surface.Softness);
	return clamp(scale * feature, minimum, maximum);
}

// One chord step: rotate a chord of the given length from the velocity toward
// the normal until its end is on the surface.
bool Step(WormholeSurface surface, SurfaceState state, float stepLength, out SurfaceState next) {
	vec4 start = state.Position;
	vec4 normal = state.Normal;
	vec4 velocity = state.Direction - normal * dot(state.Direction, normal);
	velocity /= max(length(velocity), 1e-20);

	float turn = 0.0;
	float value = SurfaceDistance(surface, start + velocity * stepLength);
	if (value != 0.0) {
		float low = -HALF_PI;
		float high = HALF_PI;
		float lowValue = SurfaceDistance(surface, start + (velocity * cos(low) + normal * sin(low)) * stepLength);
		for (int halving = 0; halving < BRACKET_HALVINGS && !(lowValue < 0.0); ++halving) {
			low *= 0.5;
			lowValue = SurfaceDistance(surface, start + (velocity * cos(low) + normal * sin(low)) * stepLength);
		}
		float highValue = SurfaceDistance(surface, start + (velocity * cos(high) + normal * sin(high)) * stepLength);
		for (int halving = 0; halving < BRACKET_HALVINGS && !(highValue > 0.0); ++halving) {
			high *= 0.5;
			highValue =
				SurfaceDistance(surface, start + (velocity * cos(high) + normal * sin(high)) * stepLength);
		}
		if (!(lowValue < 0.0 && highValue > 0.0)) {
			return false;
		}
		// Safeguarded Newton from the straight chord, bisecting whenever
		// Newton leaves the bracket.
		const float probe = 1e-3;
		for (int iteration = 0; iteration < ROOT_ITERATIONS && value != 0.0; ++iteration) {
			if (value < 0.0) {
				low = turn;
			} else {
				high = turn;
			}
			float ahead = turn + probe;
			float behind = turn - probe;
			float slope =
				(SurfaceDistance(surface, start + (velocity * cos(ahead) + normal * sin(ahead)) * stepLength) -
				 SurfaceDistance(surface, start + (velocity * cos(behind) + normal * sin(behind)) * stepLength)) /
				(2.0 * probe);
			float following = turn - value / slope;
			if (isnan(following) || isinf(following) || following <= low || following >= high) {
				following = 0.5 * (low + high);
			}
			float change = abs(following - turn);
			turn = following;
			value = SurfaceDistance(surface, start + (velocity * cos(turn) + normal * sin(turn)) * stepLength);
			if (change <= 1e-7 || high - low <= 1e-7) {
				break;
			}
		}
	}
	vec4 chord = (velocity * cos(turn) + normal * sin(turn)) * stepLength;
	vec4 end = start + chord;
	vec4 endNormal = SurfaceNormal(surface, end);
	vec4 direction = chord - endNormal * dot(chord, endNormal);
	float size = length(direction);
	if (!(size > 0.0) || any(isnan(end)) || any(isinf(end))) {
		return false;
	}
	next.Position = end;
	next.Direction = direction / size;
	next.Normal = endNormal;
	return true;
}

bool HasLeftLens(WormholeSurface surface, SurfaceState state) {
	vec3 position = state.Position.xyz;
	return dot(position, position) >= surface.LensRadius * surface.LensRadius &&
		dot(position, state.Direction.xyz) >= 0.0 && OnFlatSheet(surface, state.Position);
}

// Where a ray left the lens: -1 side A, +1 side B, 0 lost. A lost ray still
// reports where it was heading (LastSide, LastDirection: the side its w is on
// and its XYZ direction), so a pixel the step cap ran out on shows the world
// it was nearly in rather than a black hole in the picture.
struct MarchResult {
	float Side;
	vec3 Direction;
	int Steps;
	float LastSide;
	vec3 LastDirection;
};

MarchResult MarchFrom(WormholeSurface surface, SurfaceState state, vec4 steps) {
	MarchResult result;
	result.Side = 0.0;
	result.Direction = vec3(0.0);
	result.Steps = 0;
	result.LastSide = state.Position.w < 0.0 ? -1.0 : 1.0;
	result.LastDirection = normalize(state.Direction.xyz + vec3(1e-12));
	int cap = int(steps.w);
	for (int count = 0; count < cap; ++count) {
		float stepLength = StepLength(surface, state, steps.x, steps.y, steps.z);
		SurfaceState next;
		bool moved = Step(surface, state, stepLength, next);
		for (int halving = 0; !moved && halving < STEP_HALVINGS; ++halving) {
			stepLength *= 0.5;
			moved = Step(surface, state, stepLength, next);
		}
		if (!moved) {
			result.Steps = count;
			return result;
		}
		state = next;
		result.Steps = count + 1;
		vec3 position = state.Position.xyz;
		vec3 direction = normalize(state.Direction.xyz);
		result.LastSide = state.Position.w < 0.0 ? -1.0 : 1.0;
		result.LastDirection = direction;
		bool leaving = dot(position, direction) >= 0.0 && OnFlatSheet(surface, state.Position);
		bool past = dot(position, position) >= surface.LensRadius * surface.LensRadius;
		// Past the lens, or past the bounding radius on a flat sheet moving
		// away: nothing can bend the ray again.
		if (leaving && (past || length(position) > surface.Bound)) {
			result.Side = state.Position.w < 0.0 ? -1.0 : 1.0;
			result.Direction = direction;
			return result;
		}
	}
	return result;
}

// Marches a mouth-local 3D ray from one side; Side is -1 for A, +1 for B.
MarchResult March(WormholeSurface surface, float side, vec3 origin, vec3 direction, vec4 steps) {
	MarchResult unchanged;
	unchanged.Side = side;
	unchanged.Direction = direction;
	unchanged.Steps = 0;
	unchanged.LastSide = side;
	unchanged.LastDirection = direction;
	float lens = surface.LensRadius;
	float along = dot(origin, direction);
	// A line that never comes within the bounding radius only meets flat
	// space, so it is unchanged exactly. This also keeps rays grazing the
	// lens sphere, whose entry point settles badly, out of the march.
	vec3 closest = origin - direction * min(along, 0.0);
	if (along < 0.0 && dot(closest, closest) > surface.Bound * surface.Bound) {
		return unchanged;
	}
	if (along >= 0.0 && dot(origin, origin) > surface.Bound * surface.Bound) {
		return unchanged;
	}
	float outside = dot(origin, origin) - lens * lens;
	if (outside > 0.0) {
		float discriminant = along * along - outside;
		if (along >= 0.0 || discriminant <= 0.0) {
			return unchanged;
		}
		origin += direction * (-along - sqrt(discriminant));
	}
	SurfaceState start;
	if (!Settle(surface, vec4(origin, side * surface.Depth), vec4(direction, 0.0), start)) {
		// A start on the flat sheet that will not settle is a grazing ray: flat.
		return unchanged;
	}
	return MarchFrom(surface, start, steps);
}
