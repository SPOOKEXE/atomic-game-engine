// The mouths of wormholes as rays meet them. See `RayDoors.hpp`, which packs the rows.
//
// A mouth keeps all of the light and adds none. It only says where a ray goes on: a doorway
// straight on from its opening, a sphere bent, from the mouth the ray comes out at.
//
// The way to another world ends at the picture the frame has of that world, one door's alone,
// laid on the opening. Without one the ray goes by, as its world is not here to follow it in.
//
// Included by path-common.glsl.

const int MOST_DOORS = 8;
const int BEND_SAMPLES = 128;
// The angle the largest packed number stands for.
const float MOST_BEND = 25.132741228718345;
const float QUARTER_TURN = 1.5707963267948966;

// `RayDoorKind` in RayDoors.hpp.
const int DOOR_DISC = 1, DOOR_BOX = 2, DOOR_PRISM = 3, DOOR_SPHERE = 4;

// Matched by `RayDoor` in RayDoors.hpp.
struct HeldDoor {
	vec4 In[3];	 // the world to its axes, by rows
	vec4 Out[3]; // its axes to the world
	vec4 Shape;	 // x its kind, below zero when it leads to another world, yzw its sizes
};

layout(set = 2, binding = 3, std140) uniform Doors {
	uvec4 Counts; // x mouths, two a pair, z one past the mouth `doorPicture` is of, or 0
	HeldDoor Mouths[MOST_DOORS];
	uvec4 Bends[MOST_DOORS / 2 * BEND_SAMPLES / 4];
	mat4 PictureFromWorld; // to the clip space of that picture
} doors;

layout(set = 0, binding = RAY_SCENE_BUFFER - 1) uniform sampler2D doorPicture;

vec3 DoorPlace(vec4 rows[3], vec3 at) {
	return vec3(dot(rows[0], vec4(at, 1.0)), dot(rows[1], vec4(at, 1.0)), dot(rows[2], vec4(at, 1.0)));
}
vec3 DoorWay(vec4 rows[3], vec3 way) {
	return vec3(dot(rows[0].xyz, way), dot(rows[1].xyz, way), dot(rows[2].xyz, way));
}

// Whether a place on a doorway's plane is in its opening, as `OpeningDistance` has it.
bool InOpening(vec4 shape, vec2 at) {
	int kind = int(abs(shape.x));
	if (kind == DOOR_DISC) return dot(at, at) < shape.y * shape.y;
	if (kind == DOOR_BOX) return all(lessThan(abs(at), shape.yz));
	const float ROOT3 = 1.7320508075688772;
	return at.y > -shape.y / ROOT3 && ROOT3 * abs(at.x) + at.y < 2.0 / ROOT3 * shape.y;
}

// How far along a ray it comes to a mouth, or 1e30.
float DoorMet(HeldDoor door, vec3 origin, vec3 direction, float nearest) {
	vec3 from = DoorPlace(door.In, origin), along = DoorWay(door.In, direction);
	if (int(door.Shape.x) == DOOR_SPHERE) {
		float closest = -dot(from, along);
		if (closest <= nearest) return 1e30;
		vec3 past = from + along * closest;
		float by = dot(past, past);
		if (by >= door.Shape.y * door.Shape.y) return 1e30;
		// What stands before the throat hides it.
		return max(closest - sqrt(max(door.Shape.w * door.Shape.w - by, 0.0)), nearest);
	}
	if (abs(along.z) < 1e-9) return 1e30;
	float at = -from.z / along.z;
	return at > nearest && InOpening(door.Shape, from.xy + along.xy * at) ? at : 1e30;
}

vec3 DoorMiddle(int door) {
	return vec3(doors.Mouths[door].Out[0].w, doors.Mouths[door].Out[1].w, doors.Mouths[door].Out[2].w);
}

bool LeavesWorld(int door) {
	return doors.Mouths[door].Shape.x < 0.0;
}

// The light the picture of another world has where a ray meets its door.
vec3 DoorShows(vec3 place) {
	vec4 clip = doors.PictureFromWorld * vec4(place, 1.0);
	vec2 at = clip.w > 1e-6 ? vec2(0.5 + 0.5 * clip.x / clip.w, 0.5 - 0.5 * clip.y / clip.w) : vec2(0.5);
	vec2 texel = 0.5 / vec2(textureSize(doorPicture, 0));
	return max(textureLod(doorPicture, clamp(at, texel, 1.0 - texel), 0.0).rgb, vec3(0.0));
}

// The nearest mouth a ray comes to, or 1e30. It goes by `passes`, the one it has just left.
float DoorBorder(vec3 origin, vec3 direction, float nearest, int passes, out int index) {
	float border = 1e30;
	index = -1;
	for (int door = 0; door < int(doors.Counts.x); ++door) {
		if (door == passes || (LeavesWorld(door) && door + 1 != int(doors.Counts.z))) continue;
		float at = DoorMet(doors.Mouths[door], origin, direction, nearest);
		if (at >= border) continue;
		border = at;
		index = door;
	}
	return border;
}

// --- light through doors ------------------------------------------------------
//
// A room that is lit through a doorway gets all of its light from one small part of what is round
// it. Rays sent by chance find that part so seldom that their noise shows as blotches, so some of
// them are aimed at a place in an opening. Their density says how many, and the light stays right.

struct DoorAim {
	float Share;			   // of the rays that go to a door
	float Each[MOST_DOORS]; // that share by mouth
};

float DoorSpread(HeldDoor door) {
	int kind = int(abs(door.Shape.x));
	if (kind == DOOR_DISC) return 3.14159265 * door.Shape.y * door.Shape.y;
	if (kind == DOOR_BOX) return 4.0 * door.Shape.y * door.Shape.z;
	return 1.7320508 * door.Shape.y * door.Shape.y;
}

// One less the cosine of how wide a ball looks over from its middle.
float BallCap(float radius, float away) {
	float sine = radius / away, squared = sine * sine;
	return squared / (1.0 + sqrt(max(1.0 - squared, 0.0)));
}

// How many of the rays off a surface go to which door: more to one that takes up more of what
// lights it, and never so many that the rest of the world is left to chance.
DoorAim DoorsAround(vec3 at, vec3 normal) {
	DoorAim aim;
	aim.Share = 0.0;
	float sum = 0.0;
	for (int index = 0; index < MOST_DOORS; ++index) {
		aim.Each[index] = 0.0;
		if (index >= int(doors.Counts.x) || (LeavesWorld(index) && index + 1 != int(doors.Counts.z))) continue;
		HeldDoor door = doors.Mouths[index];
		vec3 off = DoorMiddle(index) - at;
		float away = length(off), facing = dot(off, normal) / max(away, 1e-6), takes;
		if (int(abs(door.Shape.x)) == DOOR_SPHERE) {
			if (away <= door.Shape.y) continue;
			takes = 2.0 * BallCap(door.Shape.y, away);
		} else {
			float spread = DoorSpread(door), towards = abs(DoorPlace(door.In, at).z) / max(away, 1e-6);
			takes = spread * towards / (away * away + spread);
		}
		// A part of a wide door is still before a surface that faces along it.
		aim.Each[index] = takes * clamp(facing + 0.5 * takes, 0.0, 1.0);
		if (aim.Each[index] < 1e-3) aim.Each[index] = 0.0;
		sum += aim.Each[index];
	}
	if (sum <= 0.0) return aim;
	aim.Share = 0.5 * sum / (sum + 0.1);
	for (int index = 0; index < MOST_DOORS; ++index) aim.Each[index] *= aim.Share / sum;
	return aim;
}

// A way to a place in one of the openings. `point.x` is less than `aim.Share`.
vec3 TowardsDoor(DoorAim aim, vec3 at, vec2 point) {
	int index = 0;
	for (; index < int(doors.Counts.x) - 1 && point.x >= aim.Each[index]; ++index) point.x -= aim.Each[index];
	point.x = clamp(point.x / max(aim.Each[index], 1e-9), 0.0, 0.99999994);
	HeldDoor door = doors.Mouths[index];
	int kind = int(abs(door.Shape.x));
	float turn = 6.28318531 * point.x;
	if (kind == DOOR_SPHERE) {
		vec3 off = DoorMiddle(index) - at;
		float away = length(off), up = 1.0 - point.y * BallCap(door.Shape.y, away);
		off /= away;
		vec3 across = normalize(cross(off, abs(off.x) < 0.9 ? vec3(1, 0, 0) : vec3(0, 1, 0)));
		return normalize(off * up + (across * cos(turn) + cross(off, across) * sin(turn)) * sqrt(max(1.0 - up * up, 0.0)));
	}
	vec2 place;
	if (kind == DOOR_DISC) place = vec2(cos(turn), sin(turn)) * (door.Shape.y * sqrt(point.y));
	else if (kind == DOOR_BOX) place = (point * 2.0 - 1.0) * door.Shape.yz;
	else {
		float down = sqrt(point.y);
		place = door.Shape.y * vec2((2.0 * point.x - 1.0) * down, (2.0 - 3.0 * down) / 1.7320508);
	}
	return normalize(DoorPlace(door.Out, vec3(place, 0.0)) - at);
}

// How likely a ray is sent this way at a door, over the unit sphere. Its share is in it.
float DoorDensity(DoorAim aim, vec3 at, vec3 direction) {
	float density = 0.0;
	for (int index = 0; index < int(doors.Counts.x); ++index) {
		if (aim.Each[index] <= 0.0) continue;
		HeldDoor door = doors.Mouths[index];
		float met = DoorMet(door, at, direction, 0.0);
		if (met >= 1e30) continue;
		if (int(abs(door.Shape.x)) == DOOR_SPHERE)
			density += aim.Each[index] / (6.28318531 * BallCap(door.Shape.y, distance(DoorMiddle(index), at)));
		else
			density += aim.Each[index] * met * met / (DoorSpread(door) * max(abs(DoorWay(door.In, direction).z), 1e-6));
	}
	return density;
}

float BendAt(int row, int sample_) {
	int at = row * BEND_SAMPLES + sample_;
	uint two = doors.Bends[at >> 3][at >> 1 & 3];
	return float(two >> uint((at & 1) * 16) & 0xffffu) * (MOST_BEND / 65535.0);
}

// Takes a ray through a mouth it has met at `at`, or round the throat and back.
//
// @return The mouth it is at after, which it does not meet again on its straight way on.
int ThroughDoor(int index, float at, inout vec3 origin, inout vec3 direction) {
	HeldDoor door = doors.Mouths[index];
	int other = index ^ 1;
	vec3 from = DoorPlace(door.In, origin), along = DoorWay(door.In, direction);
	if (int(door.Shape.x) != DOOR_SPHERE) {
		origin = DoorPlace(doors.Mouths[other].Out, vec3(from.xy + along.xy * at, 0.0));
		direction = normalize(DoorWay(doors.Mouths[other].Out, along));
		return other;
	}
	// The ray stays in the plane through the middle, so how far from there it goes by is all
	// that says how it turns.
	float flatRadius = door.Shape.y, waist = door.Shape.z;
	vec3 past = from - along * dot(from, along);
	float by = min(length(past), flatRadius);
	float inwards = sqrt(max(flatRadius * flatRadius - by * by, 0.0));
	vec3 radial = (past - along * inwards) / flatRadius;
	vec3 across = by > 1e-6 * flatRadius ? past / by : normalize(cross(along, abs(along.x) < 0.9 ? vec3(1, 0, 0) : vec3(0, 1, 0)));
	// Across the radius, on the side the ray goes to.
	across = across * (inwards / flatRadius) + along * (by / flatRadius);
	bool through = by < waist;
	// `atan`, as a driver may have a rough `asin`.
	float angle = atan(by, inwards), circles = atan(waist, sqrt(max(flatRadius * flatRadius - waist * waist, 0.0)));
	float part = through ? angle / circles : (QUARTER_TURN - angle) / max(QUARTER_TURN - circles, 1e-6);
	float place = (1.0 - sqrt(clamp(1.0 - part, 0.0, 1.0))) * float(BEND_SAMPLES - 1);
	int before = min(int(place), BEND_SAMPLES - 2), row = (index >> 1) * 2 + (through ? 0 : 1);
	float turned = mix(BendAt(row, before), BendAt(row, before + 1), place - float(before));
	vec3 leaves = radial * cos(turned) + across * sin(turned);
	// It goes by the middle as far off as it came, so that is where it goes on from.
	vec3 start = cross(leaves, cross(from, along));
	if (!through) {
		origin = DoorPlace(door.Out, start);
		direction = normalize(DoorWay(door.Out, leaves));
		return index;
	}
	// The far side of the surface is the near one's mirror image, as `ChartReflection` has it.
	start.z = -start.z;
	leaves.z = -leaves.z;
	origin = DoorPlace(doors.Mouths[other].Out, start);
	direction = normalize(DoorWay(doors.Mouths[other].Out, leaves));
	return other;
}
