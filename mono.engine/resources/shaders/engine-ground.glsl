// engine/ground: what ground made of several materials looks like at a point.
//
// Used by smooth ground, by the tiles baked from it and by an authored `Surface`. Before the
// include, name the two arrays to read, one slice for each material:
//   #define GROUND_COLOURS  rgb the colour, a the height of the relief
//   #define GROUND_RELIEFS  rg the normal, b the roughness, a the occlusion
// and define `GroundRowOf` anywhere in the program. With GROUND_TOP_ONLY defined, only the top is
// read, for tiles that look straight down.
//
// With GROUND_WIDE defined, a map far off is read in larger copies, so its repeats do not show. The
// program then also defines `GroundWrapsOf`, `GroundAlikeOf`
// and `GroundSliceOf`.
//
// With GROUND_SMALL defined, one copy of the code reads all sides in turn. That is quicker for a program that does
// much besides, whose pixels run out of registers, and slower for any other.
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
// Far off a map is read again in copies this much larger, so none is ever so small on the screen that
// its repeats show. A copy gives way while it shrinks from GROUND_PIXELS pixels to that over GROUND_WIDER.
#define GROUND_WIDER 8.0
#define GROUND_PIXELS 96.0
// Larger sizes there are.
#define GROUND_SIZES 5.0
// What a larger copy keeps of its contrast on level ground, and how many pixels wide it is blurred
// there. All of it, and sharp, would show leaves as long as houses. A slope keeps all: rock looks
// alike at any size.
#define GROUND_WIDE_CONTRAST 0.6
#define GROUND_WIDE_BLUR 4.0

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
#ifdef GROUND_WIDE
// How many times GROUND_WRAP was taken off the row's Offset, as whole numbers modulo GROUND_WIDER to
// the power of GROUND_SIZES. The larger copies go on where the small ones start again.
vec3 GroundWrapsOf(uint id);
// Whether a larger copy of a material keeps its contrast on level ground too, as rock may.
bool GroundAlikeOf(uint id);
// The slice a material's maps lie in, since several may share one.
uint GroundSliceOf(uint id);
#endif

struct GroundSample {
	vec3 Albedo;
	vec3 Normal;
	float Roughness;
	float Occlusion;
	// How much each of the four materials shows here. Together they are one.
	vec4 Shares;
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

// How one kind of patch lies: turned by an angle of its own, where the material `turns`, and then
// moved to a place of its own.
mat2 GroundTurned(float patchKind, bool turns) {
	vec2 turn = turns ? GROUND_TURNS[int(patchKind)] / float(GROUND_WRAP) : vec2(1.0, 0.0);
	return mat2(turn.x, turn.y, -turn.y, turn.x);
}
vec2 GroundStart(float patchKind) {
	return fract(vec2(0.13, 0.37) + patchKind * vec2(0.7548776662, 0.5698402910));
}

// One kind of patch. The relief comes back with its normal as a lean from -1 to 1 along `place`.
void GroundPatch(
	float slice, float patchKind, bool turns, vec2 place, vec2 placeX, vec2 placeY, out vec4 colour, out vec4 relief
) {
	mat2 turned = GroundTurned(patchKind, turns);
	vec3 at = vec3(turned * place + GroundStart(patchKind), slice);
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

#ifdef GROUND_WIDE
// The copies `size` steps larger than the maps' own. `place` is in repeats of the maps' own size.
void GroundReadWide(
	float slice, bool turns, vec2 place, vec2 wraps, vec2 placeX, vec2 placeY, float size,
	float blur, out vec4 colour, out vec4 relief
) {
	float scale = pow(GROUND_WIDER, -size);
	place = place * scale + mod(wraps * float(GROUND_WRAP) * scale, float(GROUND_WRAP));
	bool own = size < 0.5;
	scale *= own ? 1.0 : blur;
	GroundRead(slice, turns, place, placeX * scale, placeY * scale, colour, relief);
	if (own) return;
	float kept = mix(1.0, GROUND_WIDE_CONTRAST, (blur - 1.0) / (GROUND_WIDE_BLUR - 1.0));
	if (kept >= 1.0) return;
	colour = mix(textureLod(GROUND_COLOURS, vec3(0.5, 0.5, slice), 100.0), colour, kept);
	relief = mix(textureLod(GROUND_RELIEFS, vec3(0.5, 0.5, slice), 100.0) * vec4(0.0, 0.0, 1.0, 1.0), relief, kept);
}

// One material on one side, at the size that suits how far off it is.
void GroundSide(
	float slice, bool turns, vec2 place, vec2 wraps, vec2 placeX, vec2 placeY, float blur, out vec4 colour,
	out vec4 relief
) {
	float across = sqrt(max(dot(placeX, placeX), dot(placeY, placeY)));
	float size = clamp(log2(max(across * GROUND_PIXELS, 1e-6)) / log2(GROUND_WIDER), 0.0, GROUND_SIZES);
	float low = min(floor(size), GROUND_SIZES - 1.0), over = smoothstep(0.0, 1.0, size - low);
	if (over < 1.0) GroundReadWide(slice, turns, place, wraps, placeX, placeY, low, blur, colour, relief);
	if (over <= 0.0) return;
	vec4 widerColour, widerRelief;
	GroundReadWide(slice, turns, place, wraps, placeX, placeY, low + 1.0, blur, widerColour, widerRelief);
	// Halfway between two sizes the one that stands higher shows, or both would blur. At a whole
	// size the finer one was not read.
	if (over < 1.0)
		over = clamp(over + (widerColour.a - colour.a) * 6.0 * over * (1.0 - over), 0.0, 1.0);
	colour = over < 1.0 ? mix(colour, widerColour, over) : widerColour;
	relief = over < 1.0 ? mix(relief, widerRelief, over) : widerRelief;
}
#else
void GroundSide(
	float slice, bool turns, vec2 place, vec2 wraps, vec2 placeX, vec2 placeY, float blur, out vec4 colour,
	out vec4 relief
) {
	GroundRead(slice, turns, place, placeX, placeY, colour, relief);
}
#endif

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
	float level = mix(1.0, GROUND_WIDE_BLUR, smoothstep(0.75, 0.92, normal.y));

	vec3 colours[4];
	vec3 leans[4];
	vec2 rest[4];
	vec4 stands = vec4(0.0);
	for (int index = 0; index < 4; ++index) {
		if (weights[index] <= 0.02) continue;
		GroundRow row = GroundRowOf(ids[index]);
#ifdef GROUND_WIDE
		vec3 wraps = GroundWrapsOf(ids[index]);
		float blur = GroundAlikeOf(ids[index]) ? 1.0 : level, slice = float(GroundSliceOf(ids[index]));
#else
		vec3 wraps = vec3(0.0);
		float blur = level, slice = float(ids[index]);
#endif
		float scale = 1.0 / row.Repeat;
		vec3 place = at * scale + row.Offset, placeX = atX * scale, placeY = atY * scale;
		vec4 colour = vec4(0.0), relief = vec4(0.0), sideColour, sideRelief;
		vec3 lean = vec3(0.0);
#ifdef GROUND_SMALL
		for (int step = 0; step < 3; ++step) {
			// The axis the plane stands across, then the two along it.
			ivec3 axes = step == 0 ? ivec3(1, 0, 2) : step == 1 ? ivec3(0, 2, 1) : ivec3(2, 0, 1);
			float shows = sides[axes.x];
			if (shows <= 0.0) continue;
			GroundSide(
				slice, step == 0, vec2(place[axes.y], place[axes.z]), vec2(wraps[axes.y], wraps[axes.z]),
				vec2(placeX[axes.y], placeX[axes.z]), vec2(placeY[axes.y], placeY[axes.z]), blur, sideColour, sideRelief
			);
			colour += sideColour * shows;
			relief += sideRelief * shows;
			lean[axes.y] += sideRelief.x * shows;
			lean[axes.z] += sideRelief.y * shows;
		}
#else
		if (sides.y > 0.0) {
			GroundSide(slice, true, place.xz, wraps.xz, placeX.xz, placeY.xz, blur, sideColour, sideRelief);
			colour += sideColour * sides.y;
			relief += sideRelief * sides.y;
			lean.xz += sideRelief.xy * sides.y;
		}
#ifndef GROUND_TOP_ONLY
		if (sides.x > 0.0) {
			GroundSide(slice, false, place.zy, wraps.zy, placeX.zy, placeY.zy, blur, sideColour, sideRelief);
			colour += sideColour * sides.x;
			relief += sideRelief * sides.x;
			lean.zy += sideRelief.xy * sides.x;
		}
		if (sides.z > 0.0) {
			GroundSide(slice, false, place.xy, wraps.xy, placeX.xy, placeY.xy, blur, sideColour, sideRelief);
			colour += sideColour * sides.z;
			relief += sideRelief * sides.z;
			lean.xy += sideRelief.xy * sides.z;
		}
#endif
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
	ground.Shares = stands;
	return ground;
}

#endif
