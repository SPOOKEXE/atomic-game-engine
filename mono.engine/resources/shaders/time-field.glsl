// How fast time runs at a place. The twin of `TimeField` in `scene/environment/TimeVolume.hpp`:
// change both or neither, a test compares them.
//
// Define TIME_FIELD_SET and TIME_FIELD_BINDING before the include. With no volume in the world
// the buffer holds a count of 0 and every rate is 1.

struct TimeVolume {
	// Middle of a ball or box, tip of a cone; the rate in w.
	vec4 placeRate;
	// Turn of the volume, a quaternion.
	vec4 turn;
	// Ball: radius. Box: half edges. Cone: sine and cosine of half its angle, length. The
	// feather in w.
	vec4 sizeFeather;
	// Shape as 0 ball, 1 box, 2 cone, 3 everywhere. Seconds that the volume's clock is ahead
	// of the world's. Two free.
	vec4 shapeLag;
};

layout(std430, set = TIME_FIELD_SET, binding = TIME_FIELD_BINDING) readonly buffer TimeFieldRows {
	uvec4 timeVolumeCount;
	TimeVolume timeVolumes[8];
};

// How much of a volume a place has, 0 outside it to 1.
float TimeVolumeWeight(uint index, vec3 place) {
	TimeVolume volume = timeVolumes[index];
	uint shape = uint(volume.shapeLag.x);
	if (shape == 3u) return 1.0;
	vec3 offset = place - volume.placeRate.xyz;
	// Turned back by the volume's quaternion.
	vec3 twist = 2.0 * cross(-volume.turn.xyz, offset);
	vec3 local = offset + volume.turn.w * twist + cross(-volume.turn.xyz, twist);
	float outside;
	if (shape == 0u) {
		outside = length(local) - volume.sizeFeather.x;
	} else if (shape == 1u) {
		vec3 past = abs(local) - volume.sizeFeather.xyz;
		outside = max(past.x, max(past.y, past.z));
	} else {
		outside = max(
			length(local.xy) * volume.sizeFeather.y + local.z * volume.sizeFeather.x,
			-local.z - volume.sizeFeather.z
		);
	}
	if (!(outside <= 0.0)) return 0.0;
	if (volume.sizeFeather.w < 1.0e-4) return 1.0;
	float part = min(-outside / volume.sizeFeather.w, 1.0);
	return part * part * (3.0 - 2.0 * part);
}

// Own seconds in one second of the world, 0 to 4.
float TimeRateAt(vec3 place) {
	float rate = 1.0;
	for (uint index = 0u; index < timeVolumeCount.x; ++index)
		rate += (timeVolumes[index].placeRate.w - rate) * TimeVolumeWeight(index, place);
	return rate;
}
