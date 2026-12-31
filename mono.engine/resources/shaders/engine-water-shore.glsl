// The sea over a shore: the twin of `EvaluateShore` in engine/water/ShoreSurface.hpp.
//
// The same sums in the same order, so a boat on a breaker floats where it is drawn.
// A change here is a change there, and `engine.render.water-waves-gpu` compares the
// two on a device.
//
// Include engine-water.glsl first, and say which images the maps are:
//   #define WATER_SHORE_NOW shoreNow
//   #define WATER_SHORE_LAST shoreLast
// Each is an array: a layer of `ShoreCell` rows, behind it one of `ShoreWay` rows for each
// heading, and last one of `ShoreWall` rows where the map has walls.

#ifndef ENGINE_WATER_SHORE_GLSL
#define ENGINE_WATER_SHORE_GLSL

struct WaterShore {
	// The low corner of the box over X and Z.
	vec2 Corner;
	ivec2 Cells;
	float Cell;
	// Headings of the map and of the one it takes over from. None is the open sea.
	ivec2 Headings;
	// How far that is, 0 to 1.
	float Share;
	// Metres from `Corner` to the low corner of the map before, whose box is as large.
	vec2 LastShift;
	// Whether the map and the one it takes over from have walls.
	bvec2 Walls;
	// `ShoreGathering` of the waves.
	float Gathers;
};

struct WaterShoreSurface {
	WaterSurface Wave;
	// Whether the place is over the shore. The open sea has none of what follows but the
	// first two.
	bool IsShore;
	// Metres the ground stands over the still water, and metres of water on it, below
	// zero where it is dry.
	float Ground;
	float Film;
	// How the ground climbs along X and Z.
	vec2 Slope;
	// How far the wave is broken, 0 to 1.
	float Broken;
	// Metres from the middle of the wave to its crest there.
	float Height;
	// Where in the wave the place is: x 1 on the crest and -1 in the trough, y 1 halfway
	// up the front and -1 halfway down the back.
	vec2 Phase;
	// The slopes of waves too short for `grain`, squared and summed over X and Z.
	float Lost;
};

const float SHORE_QUARTER = 1.5707963;
const float SHORE_FELT_DEPTH = 6.0;
const float SHORE_FELT_FULLY = 4.0;
const float SHORE_STEEPEST_FRONT = 0.8;
const float SHORE_MOST_LEAN = 0.72;
const float SHORE_MOST_OF_DEPTH = 0.8;
const float SHORE_LEVEL_LEAN = 0.5;
const float SHORE_FASTEST_SHEET = 5.0;
const float SHORE_EDGE_SHARE = 0.14;
// `FACED_LATER_X` and `FACED_LATER_Z` in Waves.hpp.
const vec2 SHORE_FACED_LATER = vec2(0.12, 0.09);
// As `GATHERED_LEAST`.
const float SHORE_GATHERED_LEAST = 0.06;

// A number in x and how it changes for a metre along X, a metre along Z and a second in
// yzw. Sums and products with a plain number are those of the vector.
//@{
vec4 ShoreThrough(vec4 a, float value, float slope) {
	return vec4(value, a.yzw * slope);
}
vec4 ShoreTimes(vec4 a, vec4 b) {
	return vec4(a.x * b.x, a.yzw * b.x + b.yzw * a.x);
}
vec4 ShoreInverse(vec4 a) {
	float inverse_ = 1.0 / a.x;
	return ShoreThrough(a, inverse_, -inverse_ * inverse_);
}
vec4 ShoreRoot(vec4 a) {
	float root = sqrt(a.x);
	return ShoreThrough(a, root, 0.5 / root);
}
vec4 ShoreLeast(vec4 a, vec4 b) {
	return a.x < b.x ? a : b;
}
vec4 ShoreAtLeast(vec4 a, float b) {
	return a.x > b ? a : vec4(b, 0.0, 0.0, 0.0);
}
vec4 ShoreMix(vec4 a, vec4 b, vec4 share) {
	return a + ShoreTimes(b - a, share);
}
vec4 ShorePlus(vec4 a, float b) {
	return vec4(a.x + b, a.yzw);
}
vec4 ShoreStep(float low, float high, vec4 a) {
	float share = clamp((a.x - low) / (high - low), 0.0, 1.0);
	return ShoreThrough(a, share * share * (3.0 - 2.0 * share), 6.0 * share * (1.0 - share) / (high - low));
}
//@}

// Four fields of a map at a place, a row each.
struct ShoreFields {
	vec4 Row[4];
};

// The fields of one layer at a place in metres from the low corner, by the quadratic
// B-spline over the nine cells round it.
ShoreFields ShoreRead(sampler2DArray image, WaterShore shore, vec2 place, int layer) {
	vec2 cell = clamp(place / shore.Cell - 0.5, vec2(0.0), vec2(shore.Cells - 1));
	vec2 middle = floor(cell + 0.5), off = cell - middle;
	vec3 shareX = vec3(0.5 * (0.5 - off.x) * (0.5 - off.x), 0.75 - off.x * off.x, 0.5 * (0.5 + off.x) * (0.5 + off.x));
	vec3 shareZ = vec3(0.5 * (0.5 - off.y) * (0.5 - off.y), 0.75 - off.y * off.y, 0.5 * (0.5 + off.y) * (0.5 + off.y));
	vec3 slopeX = vec3(off.x - 0.5, -2.0 * off.x, 0.5 + off.x) / shore.Cell;
	vec3 slopeZ = vec3(off.y - 0.5, -2.0 * off.y, 0.5 + off.y) / shore.Cell;
	vec4 value = vec4(0.0), alongX = vec4(0.0), alongZ = vec4(0.0);
	for (int row = 0; row < 3; row++)
		for (int column = 0; column < 3; column++) {
			ivec2 at = clamp(ivec2(middle) + ivec2(column, row) - 1, ivec2(0), shore.Cells - 1);
			vec4 found = texelFetch(image, ivec3(at, layer), 0);
			value += found * shareX[column] * shareZ[row];
			alongX += found * slopeX[column] * shareZ[row];
			alongZ += found * shareX[column] * slopeZ[row];
		}
	ShoreFields fields;
	for (int field = 0; field < 4; field++)
		fields.Row[field] = vec4(value[field], alongX[field], alongZ[field], 0.0);
	return fields;
}

// The same for a layer of `ShoreWall` rows. The one in the middle tells whether there is any.
ShoreFields ShoreReadWall(sampler2DArray image, WaterShore shore, vec2 place, int layer) {
	ivec2 middle = ivec2(clamp(place / shore.Cell - 0.5, vec2(0.0), vec2(shore.Cells - 1)) + 0.5);
	if (texelFetch(image, ivec3(min(middle, shore.Cells - 1), layer), 0).z <= 0.0) {
		ShoreFields none;
		for (int field = 0; field < 4; field++) none.Row[field] = vec4(0.0);
		return none;
	}
	return ShoreRead(image, shore, place, layer);
}

// Whether metres from the low corner are in the box.
bool ShoreWithin(WaterShore shore, vec2 place) {
	return all(greaterThan(place, vec2(0.0))) && all(lessThan(place, vec2(shore.Cells) * shore.Cell));
}

// The fields of the cells of one map. At the sides of the box the sea is as deep as outside
// of it, and no sheet runs up there.
ShoreFields ShoreReadCells(sampler2DArray image, WaterShore shore, vec2 place) {
	ShoreFields cells = ShoreRead(image, shore, place, 0);
	vec2 size = vec2(shore.Cells) * shore.Cell;
	vec4 alongX = place.x * 2.0 < size.x ? vec4(place.x, 1.0, 0.0, 0.0) : vec4(size.x - place.x, -1.0, 0.0, 0.0);
	vec4 alongZ = place.y * 2.0 < size.y ? vec4(place.y, 0.0, 1.0, 0.0) : vec4(size.y - place.y, 0.0, -1.0, 0.0);
	vec4 inside = ShoreStep(0.0, min(size.x, size.y) * SHORE_EDGE_SHARE, ShoreLeast(alongX, alongZ));
	cells.Row[1] = ShorePlus(ShoreTimes(ShorePlus(cells.Row[1], -SHORE_FELT_DEPTH), inside), SHORE_FELT_DEPTH);
	cells.Row[2] = ShorePlus(ShoreTimes(ShorePlus(cells.Row[2], -1.0), inside), 1.0);
	return cells;
}

ShoreFields ShoreOpen(vec4 open) {
	ShoreFields fields;
	for (int field = 0; field < 4; field++)
		fields.Row[field] = vec4(open[field], 0.0, 0.0, 0.0);
	return fields;
}

// `fields` where the map there was still counts for a share, which is `last`.
ShoreFields ShoreMixed(WaterShore shore, ShoreFields last, ShoreFields fields) {
	for (int field = 0; field < 4; field++)
		fields.Row[field] = last.Row[field] + (fields.Row[field] - last.Row[field]) * shore.Share;
	return fields;
}

// The fields of the cells of both maps, mixed.
ShoreFields ShoreCellsMixed(WaterShore shore, vec2 place) {
	ShoreFields fields = ShoreReadCells(WATER_SHORE_NOW, shore, place);
	if (shore.Share >= 1.0) return fields;
	// The ground is the same for both, and only the one whose box it is in knows it.
	ShoreFields last = ShoreOpen(vec4(0.0, SHORE_FELT_DEPTH, 1.0, 1.0));
	last.Row[0] = fields.Row[0];
	if (shore.Headings.y > 0) {
		last = ShoreReadCells(WATER_SHORE_LAST, shore, place - shore.LastShift);
		if (!ShoreWithin(shore, place - shore.LastShift))
			last.Row[0] = fields.Row[0];
		else if (!ShoreWithin(shore, place))
			fields.Row[0] = last.Row[0];
	}
	return ShoreMixed(shore, last, fields);
}

// The height, for a wave one metre high from its middle, of a crest that leans. The
// twin of `Leaning` in ShoreSurface.cpp.
vec4 ShoreLeaning(vec4 rise, vec4 along, vec4 lean, vec4 front) {
	float angle = SHORE_QUARTER * front.x;
	vec4 sine = ShoreThrough(front, sin(angle), SHORE_QUARTER * cos(angle));
	vec4 cosine = ShoreThrough(front, cos(angle), -SHORE_QUARTER * sin(angle));
	vec4 root = ShoreRoot(ShorePlus(-ShoreTimes(lean, lean), 1.0));
	vec4 above = rise - ShoreTimes(ShoreTimes(lean, cosine), ShoreInverse(ShorePlus(root, 1.0)));
	vec4 below = ShorePlus(-ShoreTimes(lean, ShoreTimes(along, sine) + ShoreTimes(rise, cosine)), 1.0);
	return ShoreTimes(ShoreTimes(root, above), ShoreInverse(below));
}

// Whether a place in the world is in the box of the shore, or in that of a map that still
// counts, and so not open sea.
bool WaterOverShore(WaterShore shore, vec2 place) {
	vec2 over = place - shore.Corner;
	return shore.Headings.x > 0 &&
		   (ShoreWithin(shore, over) ||
			   (shore.Share < 1.0 && shore.Headings.y > 0 && ShoreWithin(shore, over - shore.LastShift)));
}

// Which of four headings the waves along a unit vector belong to.
int ShoreHeading(vec2 direction) {
	return abs(direction.x) >= abs(direction.y) ? (direction.x >= 0.0 ? 0 : 2) : (direction.y >= 0.0 ? 1 : 3);
}

// The sums over the waves at a place.
struct ShoreSums {
	// A quarter turn apart, of the waves and of what climbs the ground.
	vec4 SeaUp, SeaAside, RunUp, RunAside;
	vec4 MovedX, MovedZ;
	vec3 Velocity;
	float Crowded, Height, Lost;
};

// Adds a wave that has the phase `angle` there.
//
// @param sea How high it is there, and `run` how high it climbs.
void ShoreAdd(inout ShoreSums sums, WaterWave wave, vec4 angle, vec4 sea, vec4 run, vec4 sideways, vec4 grain) {
	float waveNumber = wave.Shape.z;
	vec4 sine = ShoreThrough(angle, sin(angle.x), cos(angle.x));
	vec4 cosine = ShoreThrough(angle, cos(angle.x), -sin(angle.x));
	// It travels across its crests, which the ground has turned.
	float number = length(angle.yz);
	float stretch = number / waveNumber;
	vec2 toward = number > 1e-6 ? angle.yz / number : wave.Shape.xy;
	float seen = WaterWaveSeen(toward, max(number, waveNumber), grain);
	float slope = sea.x * number;
	sums.Lost += slope * slope * 0.5 * (1.0 - seen * seen);
	vec4 atSea = sea * seen, atRun = run * seen;
	sums.SeaUp += ShoreTimes(atSea, cosine);
	sums.SeaAside += ShoreTimes(atSea, sine);
	sums.RunUp += ShoreTimes(atRun, cosine);
	sums.RunAside += ShoreTimes(atRun, sine);

	vec4 moved = ShoreTimes(ShoreTimes(atSea, sideways), sine) * wave.Motion.x;
	sums.MovedX -= moved * toward.x;
	sums.MovedZ -= moved * toward.y;
	float turning = atSea.x * wave.Motion.y;
	sums.Velocity += vec3(toward.x * wave.Motion.x * stretch * cosine.x, sine.x,
						 toward.y * wave.Motion.x * stretch * cosine.x) * turning;
	sums.Crowded += atSea.x * stretch;
	sums.Height += atSea.x;
}

// The surface point that rests at `rest` (world X and Z) for the first `count` waves,
// `later` seconds from now.
//
// @param grain As `WaterWaves` takes it.
WaterShoreSurface WaterShoreWaves(WaterShore shore, vec2 rest, int count, vec4 grain, float later) {
	vec2 place = rest - shore.Corner;
	ShoreFields cell = ShoreCellsMixed(shore, place);
	vec4 ground = cell.Row[0], depth = cell.Row[1], sheet = cell.Row[2], sideways = cell.Row[3];
	ShoreSums sums = ShoreSums(vec4(0.0), vec4(0.0), vec4(0.0), vec4(0.0), vec4(0.0), vec4(0.0), vec3(0.0), 0.0, 0.0, 0.0);
	float came = 0.0;
	vec4 kept = vec4(0.0);
	vec4 isLong = ShoreStep(0.5, 4.0, depth);
	// The waves by the map that takes over are added to those by the one there was, or by the
	// open sea. The places the two shift a wave to are never mixed: that would slide every
	// crest across the sea.
	for (int side = 0; side < (shore.Share < 1.0 ? 2 : 1); side++) {
		float share = side == 0 ? shore.Share : 1.0 - shore.Share;
		int headings = side == 0 ? shore.Headings.x : shore.Headings.y;
		ShoreFields wall = ShoreOpen(vec4(0.0));
		if (side == 0 ? shore.Walls.x : shore.Walls.y)
			wall = side == 0 ? ShoreReadWall(WATER_SHORE_NOW, shore, place, 1 + headings)
							 : ShoreReadWall(WATER_SHORE_LAST, shore, place - shore.LastShift, 1 + headings);
		// Near a wall the long waves come square to it and are thrown back.
		bool isWalled = wall.Row[2].x > 0.0;
		// One heading after the other, so that a pixel holds the rows of one alone, and reads none
		// that no wave goes along.
		for (int heading = 0; heading < (headings < 4 ? 1 : 4); heading++) {
			ShoreFields way = ShoreOpen(vec4(0.0, 0.0, 1.0, 0.0));
			bool isRead = false;
			for (int index = 0; index < count; index++) {
				WaterWave wave = WATER_WAVE(index);
				vec2 direction = wave.Shape.xy;
				if (headings >= 4 && ShoreHeading(direction) != heading) continue;
				if (!isRead) {
					isRead = true;
					if (headings > 0)
						way = side == 0 ? ShoreRead(WATER_SHORE_NOW, shore, place, 1 + heading)
										: ShoreRead(WATER_SHORE_LAST, shore, place - shore.LastShift, 1 + heading);
				}
				float waveNumber = wave.Shape.z;
				// Short waves are gone before the shore.
				float stays = exp(-2.2 * waveNumber * waveNumber);
				vec4 rise = ShorePlus(isLong * (1.0 - stays), stays) * wave.Shape.w * share;
				vec4 sea = ShoreTimes(rise, way.Row[2]), run = ShoreTimes(rise, way.Row[3]);
				vec4 angle = (way.Row[0] * direction.x + way.Row[1] * direction.y) * waveNumber +
							 vec4(waveNumber * dot(direction, rest) + wave.Motion.z + wave.Motion.y * -later,
								 waveNumber * direction, -wave.Motion.y);
				kept += way.Row[2] * rise.x;
				came += rise.x;
				if (!isWalled) {
					ShoreAdd(sums, wave, angle, sea, run, sideways, grain);
					continue;
				}
				vec4 faces = wall.Row[2] * stays, goesBy = ShorePlus(-faces, 1.0);
				ShoreAdd(sums, wave, angle, ShoreTimes(sea, goesBy), ShoreTimes(run, goesBy), sideways, grain);
				float square = wave.Shape.w * wave.Shape.w, gathers = shore.Gathers * square * square;
				if (gathers <= SHORE_GATHERED_LEAST) continue;
				vec4 there = vec4(waveNumber * dot(SHORE_FACED_LATER, rest) + wave.Motion.w + wave.Motion.y * -later,
					waveNumber * SHORE_FACED_LATER, -wave.Motion.y);
				vec4 comes = faces * gathers;
				sea = ShoreTimes(sea, comes);
				ShoreAdd(sums, wave, wall.Row[0] * waveNumber + there, sea, ShoreTimes(run, comes), sideways, grain);
				ShoreAdd(sums, wave, wall.Row[1] * waveNumber + there, ShoreTimes(sea, wall.Row[3]), vec4(0.0), sideways, grain);
			}
		}
	}
	vec4 seaUp = sums.SeaUp, seaAside = sums.SeaAside, runUp = sums.RunUp, runAside = sums.RunAside;
	vec4 movedX = sums.MovedX, movedZ = sums.MovedZ;
	vec3 velocity = sums.Velocity;
	float crowded = sums.Crowded, height = sums.Height, lost = sums.Lost;
	float stretch = height > 1e-6 ? crowded / height : 1.0;
	// How high the waves are here for each metre they would be on their way in without the
	// ground.
	kept = came > 1e-6 ? kept / came : vec4(1.0, 0.0, 0.0, 0.0);

	// No wave is much higher than the water is deep. What is over that has broken.
	vec4 half_ = ShoreRoot(ShorePlus(ShoreTimes(seaUp, seaUp) + ShoreTimes(seaAside, seaAside), 1e-10));
	vec4 one = ShoreInverse(half_);
	vec4 isDeep = ShoreStep(SHORE_FELT_FULLY, SHORE_FELT_DEPTH, depth);
	vec4 most = ShorePlus(ShoreAtLeast(depth, 0.0) * SHORE_MOST_OF_DEPTH + isDeep * 40.0, 0.02);
	vec4 full = half_ * 2.0;
	// Water that lost height to the ground goes on as a bore, white in front, for as long as
	// it is near the 0.42 of the depth the map lets it down to. In the lee of land a wave is
	// lower too, but far lower than the water is deep.
	vec4 high = ShoreTimes(full, ShoreInverse(most));
	vec4 whole = ShoreTimes(high, ShoreInverse(ShoreAtLeast(ShoreLeast(kept, vec4(1.0, 0.0, 0.0, 0.0)), 0.05)));
	vec4 broken = ShoreTimes(ShoreTimes(ShoreStep(0.75, 1.15, whole), ShoreStep(0.35, 0.55, high)),
		ShoreStep(0.0, 0.15, depth));
	vec4 amplitude = ShoreLeast(full, most) * 0.5;
	// In shallow water a crest leans until its front is as steep as water stands.
	vec4 isShallow = ShoreTimes(
		ShorePlus(-ShoreStep(1.5, 5.0, ShoreTimes(depth, ShoreInverse(ShoreAtLeast(full, 0.05)))), 1.0),
		ShorePlus(-isDeep, 1.0));
	float longest = count > 0 ? WATER_WAVE(0).Shape.z : 0.0;
	vec4 stands = ShoreAtLeast(ShorePlus(amplitude * (-3.0 * longest * stretch / SHORE_STEEPEST_FRONT), 1.0), 0.0);
	vec4 lean = ShoreLeast(isShallow * SHORE_MOST_LEAN, stands);
	vec4 rises = ShoreTimes(seaUp, one), alongs = -ShoreTimes(seaAside, one);
	vec4 surface = ShoreTimes(amplitude, ShoreLeaning(rises, alongs, lean, broken));

	// Over the last of the water the wave turns into a level that climbs the ground.
	vec4 climbing = ShoreRoot(ShorePlus(ShoreTimes(runUp, runUp) + ShoreTimes(runAside, runAside), 1e-10));
	vec4 atRun = ShoreInverse(climbing);
	vec4 leaned = ShoreLeaning(ShoreTimes(runUp, atRun), -ShoreTimes(runAside, atRun),
		vec4(SHORE_LEVEL_LEAN, 0.0, 0.0, 0.0), vec4(1.0, 0.0, 0.0, 0.0));
	vec4 level = ShoreTimes(climbing * 2.2, ShorePlus(leaned * 0.72, 0.2));
	vec4 isLand = ShorePlus(-ShoreStep(0.0, 0.9, depth), 1.0);
	vec4 water = ShoreMix(surface, level, isLand);
	vec4 film = water - ground;
	// On a gentle slope a thin sheet runs up, and against a wall the water stands level.
	vec4 keeps = ShorePlus(-ShoreTimes(ShorePlus(-sheet, 1.0), ShoreStep(-0.75, 0.15, ground)), 1.0);
	vec4 top = ground + (film.x > 0.0 ? ShoreTimes(film, keeps) : film);

	WaterShoreSurface result;
	result.Wave.Offset = vec3(movedX.x, top.x, movedZ.x);
	vec3 normal = vec3(top.z * movedZ.y - (1.0 + movedZ.z) * top.y,
		(1.0 + movedZ.z) * (1.0 + movedX.y) - movedX.z * movedZ.y,
		movedX.z * top.y - top.z * (1.0 + movedX.y));
	result.Wave.Normal = normalize(normal);
	result.Wave.Crowding = clamp(1.0 - normal.y, 0.0, 1.0);
	velocity.y += top.w - seaUp.w;
	// A wave that broke moves less water along, and the sheet runs up and down the slope.
	float slope = dot(ground.yz, ground.yz), climb = level.w / (slope + 0.01);
	float runs = sqrt(slope) * abs(climb);
	float share = isLand.x * (runs > SHORE_FASTEST_SHEET ? SHORE_FASTEST_SHEET / runs : 1.0);
	velocity.xz = velocity.xz * (amplitude.x * one.x * (1.0 - isLand.x)) + ground.yz * climb * share;
	result.Wave.Velocity = velocity;
	result.Ground = ground.x;
	result.Slope = ground.yz;
	result.Film = film.x > 0.0 ? film.x * keeps.x : film.x;
	result.Broken = broken.x;
	result.Height = amplitude.x;
	result.Phase = vec2(rises.x, alongs.x);
	result.Lost = lost;
	result.IsShore = true;
	return result;
}

#endif
