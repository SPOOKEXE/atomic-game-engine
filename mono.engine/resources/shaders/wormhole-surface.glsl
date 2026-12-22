// The wormhole surface and its geodesic march, ported from the CPU reference
// in `mono.engine/wormhole` (Shape.cpp, March.cpp) to float.
//
// Every function mirrors the C++ one of the same name, except that normals and
// the root find's slope come from analytic gradients where the library takes
// central differences. Lengths arrive already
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
// Crossing a crease and reaching over a sharp edge, as in March.cpp.
const float CREASE_COSINE = 0.5;
const float EDGE_REVERSE = 0.5235987755982988;
const int EDGE_HALVINGS = 6;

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

// The analytic gradients below stand in for the library's central
// differences, which float cancellation would spoil at its step. A kink (a box
// edge, an extrusion corner) takes the gradient of the side the max picks.

// Extrude with its partial derivatives in `planar` (x) and `along` (y).
float ExtrudeGradient(float planar, float along, float halfDepth, out vec2 gradient) {
	float outside = abs(along) - halfDepth;
	float sign = along < 0.0 ? -1.0 : 1.0;
	if (planar <= 0.0 && outside <= 0.0) {
		gradient = planar >= outside ? vec2(1.0, 0.0) : vec2(0.0, sign);
		return max(planar, outside);
	}
	vec2 corner = vec2(max(planar, 0.0), max(outside, 0.0));
	float size = length(corner);
	gradient = vec2(corner.x, corner.y * sign) / size;
	return size;
}

// ShapeDistance with its gradient.
float ShapeDistanceGradient(WormholeSurface surface, vec3 point, out vec3 gradient) {
	vec3 size = surface.Size;
	float radial = length(point.xy);
	vec2 outward = radial > 0.0 ? point.xy / radial : vec2(1.0, 0.0);
	switch (surface.Kind) {
	case SHAPE_DISC: {
		vec2 q = vec2(max(radial - size.x, 0.0), point.z);
		float length2 = length(q);
		vec2 g = length2 > 0.0 ? q / length2 : vec2(0.0, point.z < 0.0 ? -1.0 : 1.0);
		gradient = vec3(outward * g.x, g.y);
		return length2 - size.z;
	}
	case SHAPE_BOX: {
		vec3 q = abs(point) - size;
		vec3 signs = vec3(point.x < 0.0 ? -1.0 : 1.0, point.y < 0.0 ? -1.0 : 1.0, point.z < 0.0 ? -1.0 : 1.0);
		float largest = max(q.x, max(q.y, q.z));
		if (largest > 0.0) {
			vec3 outside = max(q, vec3(0.0));
			float length3 = length(outside);
			gradient = signs * outside / length3;
			return length3;
		}
		gradient = q.x >= q.y && q.x >= q.z ? vec3(signs.x, 0.0, 0.0)
			: (q.y >= q.z ? vec3(0.0, signs.y, 0.0) : vec3(0.0, 0.0, signs.z));
		return largest;
	}
	case SHAPE_PRISM: {
		// TriangleDistance, carrying the fold back onto the gradient.
		const float root3 = 1.7320508075688772;
		float halfSide = size.x;
		float px = abs(point.x) - halfSide;
		float py = point.y + halfSide / root3;
		bool folded = px + root3 * py > 0.0;
		if (folded) {
			float nx = (px - root3 * py) * 0.5;
			float ny = (-root3 * px - py) * 0.5;
			px = nx;
			py = ny;
		}
		px -= clamp(px, -2.0 * halfSide, 0.0);
		float length2 = length(vec2(px, py));
		float sideSign = py > 0.0 ? 1.0 : (py < 0.0 ? -1.0 : 0.0);
		vec2 g = length2 > 0.0 ? -sideSign * vec2(px, py) / length2 : vec2(0.0, -1.0);
		if (folded) {
			g = vec2(g.x - root3 * g.y, -root3 * g.x - g.y) * 0.5;
		}
		g.x *= point.x < 0.0 ? -1.0 : 1.0;
		vec2 extrude;
		float distance = ExtrudeGradient(-length2 * sideSign, point.z, size.z, extrude);
		gradient = vec3(g * extrude.x, extrude.y);
		return distance;
	}
	case SHAPE_TORUS: {
		vec2 q = vec2(radial - size.x, point.z);
		float length2 = length(q);
		vec2 g = length2 > 0.0 ? q / length2 : vec2(1.0, 0.0);
		gradient = vec3(outward * g.x, g.y);
		return length2 - size.y;
	}
	case SHAPE_CYLINDER: {
		vec2 extrude;
		float distance = ExtrudeGradient(radial - size.x, point.z, size.z, extrude);
		gradient = vec3(outward * extrude.x, extrude.y);
		return distance;
	}
	default: {
		float length3 = length(point);
		gradient = length3 > 0.0 ? point / length3 : vec3(1.0, 0.0, 0.0);
		return length3 - size.x;
	}
	}
}

// SurfaceDistance with its 4D gradient.
float SurfaceDistanceGradient(WormholeSurface surface, vec4 point, out vec4 gradient) {
	float scale = 1.0;
	float scaleSlope = 0.0;
	if (abs(point.w) < surface.Depth) {
		float along = point.w / surface.Depth;
		scale = 1.0 + (surface.Squash - 1.0) * (1.0 - along * along);
		scaleSlope = -2.0 * (surface.Squash - 1.0) * along / surface.Depth;
	}
	vec3 q = point.xyz / scale;
	vec3 shapeGradient;
	float shape = ShapeDistanceGradient(surface, q, shapeGradient);
	float throat = scale * shape;
	vec4 throatGradient = vec4(shapeGradient, scaleSlope * (shape - dot(shapeGradient, q)));
	vec2 extrude;
	float tube = ExtrudeGradient(throat, point.w, surface.Depth, extrude);
	vec4 tubeGradient = throatGradient * extrude.x + vec4(0.0, 0.0, 0.0, extrude.y);
	float sheet = surface.Depth - abs(point.w);
	vec4 sheetGradient = vec4(0.0, 0.0, 0.0, point.w < 0.0 ? 1.0 : -1.0);
	float radius = surface.Softness;
	if (radius <= 0.0) {
		gradient = sheet < tube ? sheetGradient : tubeGradient;
		return min(sheet, tube);
	}
	// SmoothMinimum: d/da is the weight, d/db its complement.
	float weight = clamp(0.5 + 0.5 * (tube - sheet) / radius, 0.0, 1.0);
	gradient = sheetGradient * weight + tubeGradient * (1.0 - weight);
	return tube + (sheet - tube) * weight - radius * weight * (1.0 - weight);
}

vec4 SurfaceNormal(WormholeSurface surface, vec4 point) {
	vec4 gradient;
	SurfaceDistanceGradient(surface, point, gradient);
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

// `OpeningDistance` in Shape.cpp for the shapes with a flat face: the signed
// distance in the XY plane to the opening, negative inside. Zero for a shape
// without one.
float OpeningDistance(WormholeSurface surface, vec2 at) {
	switch (surface.Kind) {
	case SHAPE_DISC:
	case SHAPE_CYLINDER:
		return length(at) - surface.Size.x;
	case SHAPE_BOX:
		return max(abs(at.x) - surface.Size.x, abs(at.y) - surface.Size.y);
	case SHAPE_PRISM:
		return TriangleDistance(at.x, at.y, surface.Size.x);
	default:
		return 0.0;
	}
}

// How far a point on a flat mouth face is from the face's rim.
float FlatFaceReach(WormholeSurface surface, vec4 point) {
	float scale = SquashScale(surface, point.w);
	return -scale * min(OpeningDistance(surface, point.xy / scale), 0.0);
}

float StepLength(WormholeSurface surface, SurfaceState state, float minimum, float maximum, float scale) {
	float toShape = ThroatDistance(surface, state.Position);
	if (toShape > surface.Softness) {
		return clamp(toShape - surface.Softness + minimum, minimum, maximum);
	}
	float toRim = max(surface.Depth - abs(state.Position.w), 0.0);
	float wall = max(surface.Feature, FlatFaceReach(surface, state.Position));
	float feature = max(max(toShape, 0.0) + min(toRim, wall), surface.Softness);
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
	// The gradient at the latest chord end: Newton's slope, then the end normal.
	vec4 gradient;
	float value = SurfaceDistanceGradient(surface, start + velocity * stepLength, gradient);
	if (value != 0.0) {
		float low = -HALF_PI;
		float high = HALF_PI;
		float lowValue = SurfaceDistance(surface, start + (velocity * cos(low) + normal * sin(low)) * stepLength);
		for (int halving = 0; halving < BRACKET_HALVINGS && !(lowValue < 0.0); ++halving) {
			low *= 0.5;
			lowValue = SurfaceDistance(surface, start + (velocity * cos(low) + normal * sin(low)) * stepLength);
		}
		float reverse = EDGE_REVERSE;
		for (int halving = 0; halving < EDGE_HALVINGS && !(lowValue < 0.0); ++halving) {
			low = reverse - PI;
			lowValue = SurfaceDistance(surface, start + (velocity * cos(low) + normal * sin(low)) * stepLength);
			reverse *= 0.5;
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
		for (int iteration = 0; iteration < ROOT_ITERATIONS && value != 0.0; ++iteration) {
			if (value < 0.0) {
				low = turn;
			} else {
				high = turn;
			}
			// The chord end moves along the chord turned a quarter further.
			float slope = dot(gradient, (normal * cos(turn) - velocity * sin(turn)) * stepLength);
			float following = turn - value / slope;
			if (isnan(following) || isinf(following) || following <= low || following >= high) {
				following = 0.5 * (low + high);
			}
			float change = abs(following - turn);
			turn = following;
			value = SurfaceDistanceGradient(
				surface, start + (velocity * cos(turn) + normal * sin(turn)) * stepLength, gradient
			);
			if (change <= 1e-7 || high - low <= 1e-7) {
				break;
			}
		}
	}
	vec4 chord = (velocity * cos(turn) + normal * sin(turn)) * stepLength;
	vec4 end = start + chord;
	float gradientSize = length(gradient);
	vec4 endNormal = gradientSize > 0.0 ? gradient / gradientSize : vec4(0.0);
	// Across a crease the velocity is carried over as if the two faces were
	// unfolded flat; the projected chord would lose the part along the crease.
	float bend = dot(normal, endNormal);
	vec4 carried = bend < CREASE_COSINE && bend > -0.99
		? velocity - (normal + endNormal) * (dot(velocity, endNormal) / (1.0 + bend))
		: chord;
	vec4 direction = carried - endNormal * dot(carried, endNormal);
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
