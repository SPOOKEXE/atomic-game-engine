// engine/ground: what ground made of several materials looks like at a point.
//
// Used by smooth ground, by the tiles baked from it and by an authored `Surface`. Before the
// include, name the two arrays to read, one slice for each material:
//   #define GROUND_COLOURS  rgb the colour, a the height of the relief
//   #define GROUND_RELIEFS  rg the normal, b the roughness, a the occlusion
// and define `GroundRowOf` anywhere in the program. With GROUND_TOP_ONLY defined, only the top is
// read, for tiles that look straight down.
//
// Places are metres from an anchor the caller picks: the eye, a tile's corner, a ray's start. It
// reads no derivatives, camera or light of its own, so any stage can call it.

#ifndef ENGINE_GROUND_GLSL
#define ENGINE_GROUND_GLSL

// Repeats after which the choice of patches starts again. Each turn in GROUND_TURNS is a whole number
// over this one, so a turned map meets itself there as well.
#define GROUND_WRAP 65
// Cells of the noise that chooses them over that length. More hide stripes better from afar, fewer
// keep stones and cracks in one piece close by.
#define GROUND_CELLS 39

// The cosine and sine of what each kind of patch is turned by, times GROUND_WRAP.
const vec2 GROUND_TURNS[9] = vec2[](
	vec2(65, 0), vec2(39, 52), vec2(-16, 63), vec2(-56, 33), vec2(-60, -25), vec2(-25, -60), vec2(33, -56),
	vec2(63, -16), vec2(52, 39)
);

struct GroundRow {
	// Multiplies the map.
	vec3 Colour;
	// Metres one copy of the maps covers.
	float Repeat;
	// The anchor's place in metres over `Repeat`, wrapped at GROUND_WRAP. Work it out in doubles on
	// the CPU, so nothing slides when the anchor or the world's origin moves.
	vec3 Offset;
};

GroundRow GroundRowOf(uint id);

struct GroundSample {
	vec3 Albedo;
	vec3 Normal;
	float Roughness;
	float Occlusion;
};

float GroundHash(uvec2 cell) {
	cell %= uint(GROUND_CELLS);
	uint mixed = cell.x * 1597334677u ^ cell.y * 3812015801u;
	mixed = (mixed ^ (mixed >> 15)) * 2246822519u;
	return float((mixed ^ (mixed >> 13)) & 0xFFFFu) / 65535.0;
}

// Smooth noise from 0 to 1. `place` is in repeats.
float GroundNoise(vec2 place) {
	place *= float(GROUND_CELLS) / float(GROUND_WRAP);
	vec2 whole = floor(place), part = place - whole;
	part = part * part * (3.0 - 2.0 * part);
	// Wrapped before it is a whole number, since the remainder of a negative one is not defined.
	uvec2 cell = uvec2(mod(whole, float(GROUND_CELLS)) + 0.5);
	return mix(
		mix(GroundHash(cell), GroundHash(cell + uvec2(1, 0)), part.x),
		mix(GroundHash(cell + uvec2(0, 1)), GroundHash(cell + uvec2(1, 1)), part.x),
		part.y
	);
}

// One kind of patch: the maps read from a place of its own and, for `turns`, turned by an angle of its
// own. The relief comes back with its normal as a lean from -1 to 1 along `place`.
void GroundPatch(
	float slice, float patchKind, bool turns, vec2 place, vec2 placeX, vec2 placeY, out vec4 colour, out vec4 relief
) {
	vec2 turn = turns ? GROUND_TURNS[int(patchKind)] / float(GROUND_WRAP) : vec2(1.0, 0.0);
	mat2 turned = mat2(turn.x, turn.y, -turn.y, turn.x);
	vec2 start = fract(vec2(0.13, 0.37) + patchKind * vec2(0.7548776662, 0.5698402910));
	vec3 at = vec3(turned * place + start, slice);
	placeX = turned * placeX;
	placeY = turned * placeY;
	colour = textureGrad(GROUND_COLOURS, at, placeX, placeY);
	relief = textureGrad(GROUND_RELIEFS, at, placeX, placeY);
	relief.xy = (relief.xy * 2.0 - 1.0) * turned;
}

// One material on one side of the ground. Neighbouring patches differ in kind, so no copy lies beside
// itself. Both are read only where two patches meet, and there the one whose relief stands higher
// shows. Only the top turns: what lies in level bands on a cliff stays level.
void GroundRead(
	float slice, bool turns, vec2 place, vec2 placeX, vec2 placeY, out vec4 colour, out vec4 relief
) {
	// A pixel wider than a whole copy sees the average of the maps wherever it reads.
	if (max(dot(placeX, placeX), dot(placeY, placeY)) > 1.0) {
		GroundPatch(slice, 0.0, false, place, placeX, placeY, colour, relief);
		return;
	}
	float kind = GroundNoise(place) * 8.0, low = min(floor(kind), 7.0);
	float over = clamp((kind - low - 0.5) * 2.0 + 0.5, 0.0, 1.0);
	GroundPatch(slice, over < 1.0 ? low : low + 1.0, turns, place, placeX, placeY, colour, relief);
	if (over <= 0.0 || over >= 1.0) return;
	vec4 nextColour, nextRelief;
	GroundPatch(slice, low + 1.0, turns, place, placeX, placeY, nextColour, nextRelief);
	over = clamp(over + (nextColour.a - colour.a) * 6.0 * over * (1.0 - over), 0.0, 1.0);
	colour = mix(colour, nextColour, over);
	relief = mix(relief, nextRelief, over);
}

// `at` is metres from the anchor, `atX` and `atY` are its steps from pixel to pixel. `ids` are slices
// and `weights` how much of each lies here; they need not add up to one, but one must be above zero.
GroundSample GroundMaterial(vec3 at, vec3 atX, vec3 atY, vec3 normal, uvec4 ids, vec4 weights) {
#ifdef GROUND_TOP_ONLY
	vec3 sides = vec3(0.0, 1.0, 0.0);
#else
	vec3 sides = pow(abs(normal), vec3(4.0));
	sides /= sides.x + sides.y + sides.z;
	// A side that hardly shows is not worth its reads.
	sides = max(sides - 0.08, 0.0);
	sides /= sides.x + sides.y + sides.z;
#endif
	weights /= weights.x + weights.y + weights.z + weights.w;

	vec3 colours[4];
	vec3 leans[4];
	vec2 rest[4];
	vec4 stands = vec4(0.0);
	for (int index = 0; index < 4; ++index) {
		if (weights[index] <= 0.02) continue;
		GroundRow row = GroundRowOf(ids[index]);
		float scale = 1.0 / row.Repeat, slice = float(ids[index]);
		vec3 place = at * scale + row.Offset, placeX = atX * scale, placeY = atY * scale;
		vec4 colour = vec4(0.0), relief = vec4(0.0), sideColour, sideRelief;
		vec3 lean = vec3(0.0);
		if (sides.y > 0.0) {
			GroundRead(slice, true, place.xz, placeX.xz, placeY.xz, sideColour, sideRelief);
			colour += sideColour * sides.y;
			relief += sideRelief * sides.y;
			lean.xz += sideRelief.xy * sides.y;
		}
#ifndef GROUND_TOP_ONLY
		if (sides.x > 0.0) {
			GroundRead(slice, false, place.zy, placeX.zy, placeY.zy, sideColour, sideRelief);
			colour += sideColour * sides.x;
			relief += sideRelief * sides.x;
			lean.zy += sideRelief.xy * sides.x;
		}
		if (sides.z > 0.0) {
			GroundRead(slice, false, place.xy, placeX.xy, placeY.xy, sideColour, sideRelief);
			colour += sideColour * sides.z;
			relief += sideRelief * sides.z;
			lean.xy += sideRelief.xy * sides.z;
		}
#endif
		colours[index] = colour.rgb * row.Colour;
		leans[index] = lean;
		rest[index] = relief.zw;
		// The relief decides where two materials meet. It counts for less where there is little of
		// one, so a material comes in without a step.
		stands[index] = weights[index] + colour.a * 0.5 * min(1.0, (weights[index] - 0.02) * 8.0);
	}
	float most = max(max(stands.x, stands.y), max(stands.z, stands.w));
	stands = max(stands - (most - 0.2), 0.0);
	stands /= stands.x + stands.y + stands.z + stands.w;

	GroundSample ground;
	ground.Albedo = vec3(0.0);
	vec3 lean = vec3(0.0);
	vec2 roughOccluded = vec2(0.0);
	for (int index = 0; index < 4; ++index) {
		if (stands[index] <= 0.0) continue;
		ground.Albedo += colours[index] * stands[index];
		lean += leans[index] * stands[index];
		roughOccluded += rest[index] * stands[index];
	}
	ground.Normal = normalize(normal * sqrt(max(1.0 - dot(lean, lean), 0.01)) + lean);
	ground.Roughness = roughOccluded.x;
	ground.Occlusion = roughOccluded.y;
	return ground;
}

#endif
