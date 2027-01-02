// engine/look: what the engine's own looks (`engine.Burn`, `engine.Grass` and the
// rest) are written with. Patterns are in the part's own space, so they turn and
// move with it. The script's `Vertex` has to call `PassObjectSpace(v)` first.

#include "engine-noise.glsl"

// The fragment in the part's space, with lengths divided by the look's `size`.
struct Look {
	vec3 P;      // position from the part's origin
	vec3 N;      // geometric normal
	vec3 V;      // towards the eye
	vec3 Eye;    // the eye's position
	vec3 Up;     // world up
	float Bend;  // surface curvature: one over the radius, 0 on a flat face
	vec4 Turn;   // the part's rotation, for `LookToWorld`
	float Size;
};

vec3 LookToWorld(Look k, vec3 direction) {
	vec3 twice = 2.0 * cross(k.Turn.xyz, direction);
	return direction + k.Turn.w * twice + cross(k.Turn.xyz, twice);
}

vec3 LookToPart(vec4 turn, vec3 direction) {
	vec3 twice = 2.0 * cross(-turn.xyz, direction);
	return direction + turn.w * twice + cross(-turn.xyz, twice);
}

Look ReadLook(SurfaceInput i, float size) {
	Look k;
	k.Size = max(size, 1e-3);
	k.Turn = normalize(i.Attributes[2]);
	k.P = i.Attributes[3].xyz / k.Size;
	k.N = LookToPart(k.Turn, i.Normal);
	k.V = LookToPart(k.Turn, i.View);
	k.Eye = k.P + LookToPart(k.Turn, lighting.Eye.xyz - i.WorldPosition) / k.Size;
	k.Up = LookToPart(k.Turn, PlaceUp(i.WorldPosition));
	float bend = length(dFdx(i.Normal)) + length(dFdy(i.Normal));
	float moved = length(dFdx(i.WorldPosition)) + length(dFdy(i.WorldPosition));
	k.Bend = clamp(bend / max(moved, 1e-6) * k.Size, 0.0, 8.0);
	return k;
}

float LookFbm(vec3 p) {
	return LookNoise(p) * 0.533 + LookNoise(p * 2.03 + 17.1) * 0.267 + LookNoise(p * 4.1 + 5.3) * 0.133 +
		   LookNoise(p * 8.3 + 9.7) * 0.067;
}

// Nearest and second nearest feature of a jittered grid: distances in x and y, and
// the nearest one's own random number in z. `toward` points at the nearest.
vec3 LookCells(vec3 p, out vec3 toward) {
	vec3 cell = floor(p);
	vec3 f = p - cell;
	vec3 best = vec3(9.0, 9.0, 0.0);
	toward = vec3(0.0);
	for (int z = -1; z <= 1; z++)
		for (int y = -1; y <= 1; y++)
			for (int x = -1; x <= 1; x++) {
				vec3 step = vec3(x, y, z);
				vec3 offset = step + 0.1 + 0.8 * LookHash3(cell + step) - f;
				float distance = dot(offset, offset);
				if (distance < best.x) {
					best = vec3(distance, best.x, LookHash(cell + step + 71.0));
					toward = offset;
				} else if (distance < best.y) {
					best.y = distance;
				}
			}
	return vec3(sqrt(best.xy), best.z);
}

// A saturated colour around the wheel, `hue` 0 to 1.
vec3 LookHue(float hue) {
	return clamp(abs(fract(hue + vec3(0.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0) - 1.0, 0.0, 1.0);
}

// A colour that no light changes. The frame's tonemap still applies.
void LookUnlit(inout SurfaceOutput o, vec3 colour) {
	o.Albedo = vec3(0.0);
	o.Specular = 0.0;
	o.Roughness = 1.0;
	o.Metalness = 0.0;
	o.Emissive = colour;
}

// Keeps `coverage` of the surface. A part with any Transparency blends it, and an
// opaque one dithers, so a soft look works on both.
void LookCover(Look k, inout SurfaceOutput o, float coverage) {
	if (dot(k.N, k.V) < 0.0 && inColour.a < 0.995) discard;
	if (inColour.a < 0.995) {
		if (coverage < 0.004) discard;
		o.Alpha = clamp(coverage, 0.0, 1.0) * inColour.a;
	} else {
		float noise = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
		if (coverage <= noise * 0.98 + 0.01) discard;
	}
}

// The normal tilted by the gradient of a height field in the part's space.
vec3 LookBump(vec3 normal, vec3 gradient) {
	return normalize(normal - (gradient - normal * dot(gradient, normal)));
}

// Where the eye's ray crosses the plane through the part's origin that faces the
// eye, for sprites drawn inside the part: x right, y up, about 1 at the edge.
vec2 LookSprite(Look k) {
	vec3 forward = normalize(k.Eye);
	vec3 right = normalize(cross(abs(dot(k.Up, forward)) > 0.999 ? vec3(1.0, 0.0, 0.0) : k.Up, forward));
	vec3 at = k.P - k.V * (dot(k.P, forward) / max(dot(k.V, forward), 1e-3));
	return vec2(dot(at, right), dot(at, cross(forward, right)));
}

// A point of the part on that plane, as the eye sees it.
vec2 LookProject(Look k, vec3 point) {
	vec3 forward = normalize(k.Eye);
	vec3 right = normalize(cross(abs(dot(k.Up, forward)) > 0.999 ? vec3(1.0, 0.0, 0.0) : k.Up, forward));
	vec3 at = k.Eye + (point - k.Eye) * (length(k.Eye) / max(length(k.Eye) - dot(point, forward), 1e-3));
	return vec2(dot(at, right), dot(at, cross(forward, right)));
}

// How far the eye's ray runs inside the part, taking it for a ball.
float LookChord(Look k) {
	return max(2.0 * dot(k.P, k.V), 0.0);
}

// For a surface `Inflate`d by `height`: how far above the body the eye's ray stays,
// as a share of `height`. Below 0 the ray reaches the body.
float LookClearance(Look k, float height) {
	float facing = max(dot(k.N, k.V), 0.0);
	if (k.Bend < 0.05) return -1.0;
	return 1.0 - (1.0 - sqrt(1.0 - min(facing * facing, 1.0))) / (k.Bend * height);
}

// The point `along` the eye's ray into an inflated shell: its height above the body
// in w, and the outward normal of the body under it.
vec4 LookShell(Look k, float height, float along, out vec3 normal) {
	float radius = 1.0 / max(k.Bend, 1e-3);
	vec3 from = k.N * radius - k.V * along;
	float reach = length(from);
	normal = from / reach;
	return vec4(k.P - k.V * along, height + reach - radius);
}

// How far to walk a shell before the ray has left it or reached the body.
float LookShellReach(Look k, float height) {
	float facing = max(dot(k.N, k.V), 0.02);
	if (k.Bend < 0.05) return min(height / facing, height * 8.0);
	float radius = 1.0 / k.Bend;
	float inner = max(radius - height, 0.0);
	float under = facing * facing * radius * radius - radius * radius + inner * inner;
	return under > 0.0 ? facing * radius - sqrt(under) : 2.0 * facing * radius;
}

// The distance to the edge of a flat face, or a large number on a curved surface,
// whose edge `LookClearance` finds. Reads the face's own 0 to 1 UVs.
float LookFlatEdge(Look k, SurfaceInput i) {
	if (k.Bend >= 0.05) return 1e3;
	vec2 edge = min(i.MeshUV, 1.0 - i.MeshUV);
	vec2 across = max(length(vec2(dFdx(i.MeshUV.x), dFdy(i.MeshUV.x))) * vec2(1, 0) +
						  length(vec2(dFdx(i.MeshUV.y), dFdy(i.MeshUV.y))) * vec2(0, 1),
					  vec2(1e-6));
	float pixel = max(length(dFdx(i.WorldPosition)), length(dFdy(i.WorldPosition))) / k.Size;
	return min(edge.x / across.x, edge.y / across.y) * pixel;
}

// Coloured balls floating inside the part: colour id in x, how near the ray passes
// in y (0 centre, 1 edge, above 1 a miss) and the depth along it in z. `density` is
// balls per `size`, `radius` is in cells and `drift` moves them.
vec3 LookMotes(Look k, float density, float radius, float drift) {
	vec3 best = vec3(0.0, 9.0, 0.0);
	float chord = LookChord(k);
	for (int index = 0; index < 28; index++) {
		float along = chord * (float(index) + 0.5) / 28.0;
		vec3 at = (k.P - k.V * along) * density;
		vec3 cell = floor(at);
		vec3 random = LookHash3(cell);
		vec3 centre = cell + 0.5 + 0.28 * sin(random * 6.28 + drift * (0.5 + random.yzx));
		if (length(centre) > density * (length(k.P) - radius / density)) continue;
		vec3 away = centre - k.P * density;
		float miss = length(away + k.V * dot(away, -k.V)) / (radius * (0.6 + 0.4 * random.x));
		if (miss < best.y) best = vec3(LookHash(cell + 5.0), miss, along);
		if (best.y < 1.0) break;
	}
	return best;
}

// Glowing nodes over a ball joined by threads: x the threads, y the nodes.
vec2 LookNetwork(Look k, int count, float radius, float width, float time) {
	vec2 at = LookSprite(k);
	vec2 points[42];
	count = min(count, 42);
	for (int index = 0; index < count; index++) {
		float y = 1.0 - (float(index) + 0.5) * 2.0 / float(count);
		float turn = float(index) * 2.39996 + time * 0.15;
		vec3 point = vec3(cos(turn) * sqrt(1.0 - y * y), y, sin(turn) * sqrt(1.0 - y * y));
		points[index] = LookProject(k, point * radius * (0.96 + 0.04 * sin(time + float(index) * 1.7)));
	}
	vec2 glow = vec2(0.0);
	for (int index = 0; index < count; index++) {
		float node = length(at - points[index]);
		glow.y = max(glow.y, smoothstep(width * 4.5, width * 2.5, node) + 0.35 * exp(-node / (width * 5.0)));
		for (int link = 0; link < 3; link++) {
			int other = index + (count > 20 ? (link == 0 ? 5 : link == 1 ? 8 : 13) : (link == 0 ? 2 : link == 1 ? 3 : 5));
			if (other >= count) continue;
			vec2 line = points[other] - points[index];
			vec2 from = at - points[index];
			float miss = length(from - line * clamp(dot(from, line) / max(dot(line, line), 1e-6), 0.0, 1.0));
			glow.x = max(glow.x, smoothstep(width * 1.2, width * 0.5, miss) + 0.25 * exp(-miss / (width * 3.0)));
		}
	}
	return glow;
}

// A tile grid over the mesh's UVs: the place within the tile in xy, and the
// distance to its edge in z. `tile` is the tile's own number.
vec3 LookTiles(vec2 uv, vec2 count, out vec2 tile) {
	vec2 at = uv * count;
	tile = mod(floor(at), count);
	vec2 within = fract(at);
	vec2 edge = min(within, 1.0 - within);
	return vec3(within, min(edge.x, edge.y));
}

// A line of `width` around 0 of `distance`, one pixel soft.
float LookLine(float distance, float width) {
	float soft = max(fwidth(distance), 1e-5);
	return 1.0 - smoothstep(width, width + soft, abs(distance));
}
